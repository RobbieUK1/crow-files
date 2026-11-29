// crow-files: crow-thumbd, the background thumbnail service (spec: "Thumbnail
// service").
//
//   crow-thumbd                 run the service (systemd starts it)
//   crow-thumbd --status        what it is doing, in plain words
//   crow-thumbd --status-json   the same, as JSON
//   crow-thumbd --watch-json    one JSON status line per change, forever (for the top bar)
//   crow-thumbd --pause | --resume | --scan-now
//   crow-thumbd --classify PATH... | --mounts   storage diagnostics

#include "CrowPaths.h"
#include "DBusApi.h"
#include "LocationDetector.h"
#include "RcloneMountCheck.h"
#include "Service.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusReply>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSocketNotifier>
#include <QTextStream>
#include <QTimer>

#include <csignal>
#include <cstdio>
#include <sys/socket.h>
#include <unistd.h>

namespace {

int g_signalPipe[2] = { -1, -1 };

void onSignal(int)
{
    const char byte = 1;
    [[maybe_unused]] auto n = ::write(g_signalPipe[1], &byte, 1);
}

QString tildePath(const QString &path)
{
    const QString home = QDir::homePath();
    return path.startsWith(home + QLatin1Char('/')) ? QStringLiteral("~") + path.mid(home.size()) : path;
}

QString ago(qint64 secs)
{
    if (secs <= 0)
        return QStringLiteral("never scanned");
    const qint64 d = QDateTime::currentSecsSinceEpoch() - secs;
    if (d < 60)
        return QStringLiteral("scanned just now");
    if (d < 3600)
        return QStringLiteral("scanned %1 min ago").arg(d / 60);
    if (d < 86400)
        return QStringLiteral("scanned %1 h ago").arg(d / 3600);
    return QStringLiteral("scanned %1 days ago").arg(d / 86400);
}

void printStatus(QTextStream &out, const QJsonObject &s)
{
    const QJsonObject q = s.value(QStringLiteral("queued_by_priority")).toObject();
    const QJsonObject n = s.value(QStringLiteral("session")).toObject();
    out << "Crow Files thumbnails: " << s.value(QStringLiteral("state")).toString()
        << (s.value(QStringLiteral("scanning")).toBool() ? " (scanning folders)" : "") << '\n';
    out << "  Waiting: " << s.value(QStringLiteral("queued")).toInt()
        << " (on screen " << q.value(QStringLiteral("visible")).toInt()
        << ", open folders " << q.value(QStringLiteral("open_folder")).toInt()
        << ", watched " << q.value(QStringLiteral("watched")).toInt()
        << ", background " << q.value(QStringLiteral("background")).toInt() << ")"
        << "   Working on: " << s.value(QStringLiteral("running")).toInt() << '\n';
    out << "  Since start: " << n.value(QStringLiteral("made")).toInteger() << " made, "
        << n.value(QStringLiteral("already_cached")).toInteger() << " already cached, "
        << n.value(QStringLiteral("skipped")).toInteger() << " skipped, "
        << n.value(QStringLiteral("failed")).toInteger() << " failed, "
        << n.value(QStringLiteral("errors")).toInteger() << " read errors\n";
    const QJsonObject from = n.value(QStringLiteral("made_from")).toObject();
    if (!from.isEmpty()) {
        // Plain words for each source (spec: "Sources, cheapest first").
        static const QHash<QString, QString> words {
            { QStringLiteral("embedded"), QStringLiteral("preview inside the file") },
            { QStringLiteral("embedded + embedded (small)"), QStringLiteral("preview inside the file (small)") },
            { QStringLiteral("cover art"), QStringLiteral("album cover") },
            { QStringLiteral("drive"), QStringLiteral("Google Drive's own thumbnail") },
            { QStringLiteral("decode"), QStringLiteral("whole file read") },
            { QStringLiteral("embedded + decode"), QStringLiteral("preview + whole file read") },
        };
        QStringList parts;
        for (auto it = from.constBegin(); it != from.constEnd(); ++it)
            parts << QStringLiteral("%1 %2").arg(it.value().toInteger()).arg(words.value(it.key(), it.key()));
        out << "  Made from: " << parts.join(QStringLiteral(", ")) << '\n';
    }

    const QJsonArray watches = s.value(QStringLiteral("watches")).toArray();
    if (watches.isEmpty()) {
        out << "  No watched folders yet. Add one in the settings file below.\n";
    } else {
        out << "  Watched folders:\n";
        for (const QJsonValue &v : watches) {
            const QJsonObject w = v.toObject();
            out << "    " << tildePath(w.value(QStringLiteral("path")).toString())
                << "  [" << w.value(QStringLiteral("kind")).toString() << "]  ";
            if (w.value(QStringLiteral("offline")).toBool())
                out << "offline";
            else if (w.value(QStringLiteral("paused")).toBool())
                out << "paused";
            else if (!w.value(QStringLiteral("precache")).toBool())
                out << "not pre-cached (set precache = true to crawl it)";
            else if (w.value(QStringLiteral("scanning")).toBool())
                out << "scanning now...";
            else
                out << w.value(QStringLiteral("files")).toInt() << " pictures/videos, "
                    << ago(w.value(QStringLiteral("last_scan")).toInteger());
            if (w.contains(QStringLiteral("error")) && !w.value(QStringLiteral("offline")).toBool())
                out << "  PROBLEM: " << w.value(QStringLiteral("error")).toString();
            out << '\n';
        }
    }
    for (const QJsonValue &v : s.value(QStringLiteral("locations")).toArray()) {
        const QJsonObject l = v.toObject();
        if (!l.value(QStringLiteral("offline")).toBool())
            continue;
        out << "  OFFLINE: " << tildePath(l.value(QStringLiteral("root")).toString()) << " ("
            << l.value(QStringLiteral("reason")).toString() << "). Cached thumbnails stay; checking again every 30 s.\n";
    }
    for (const QJsonValue &v : s.value(QStringLiteral("google_drive")).toArray()) {
        const QJsonObject d = v.toObject();
        out << "  Google Drive (\"" << d.value(QStringLiteral("remote")).toString() << "\"): "
            << (d.value(QStringLiteral("signed_in")).toBool() ? "signed in via rclone" : "not signed in") << ", "
            << d.value(QStringLiteral("thumbnails_fetched")).toInteger() << " thumbnails fetched, "
            << d.value(QStringLiteral("api_calls")).toInteger() << " requests";
        if (d.contains(QStringLiteral("error")))
            out << "  PROBLEM: " << d.value(QStringLiteral("error")).toString();
        out << '\n';
    }
    out << "  Settings: " << tildePath(s.value(QStringLiteral("config_path")).toString()) << '\n';
    if (s.contains(QStringLiteral("config_error")))
        out << "  SETTINGS PROBLEM (using the last good settings): "
            << s.value(QStringLiteral("config_error")).toString() << '\n';
}

int runClient(const QString &method, const QVariantList &args, QString *reply)
{
    QDBusMessage call = QDBusMessage::createMethodCall(QString::fromLatin1(crow::kThumbdService),
                                                       QString::fromLatin1(crow::kThumbdPath),
                                                       QString::fromLatin1(crow::kThumbdInterface), method);
    call.setArguments(args);
    // Asking how it's doing must not start it: that's systemd's job, and on
    // a test bus it would start the installed copy instead of the one under test.
    call.setAutoStartService(false);
    const QDBusMessage message = QDBusConnection::sessionBus().call(call, QDBus::Block, 5000);
    if (message.type() == QDBusMessage::ErrorMessage) {
        QTextStream(stderr) << "crow-thumbd is not running (" << message.errorMessage() << ").\n"
                            << "Start it with: systemctl --user start crow-thumbd\n";
        return 1;
    }
    if (reply && !message.arguments().isEmpty())
        *reply = message.arguments().constFirst().toString();
    return 0;
}

// For the top-bar widget: a line whenever the status changes, and
// {"state":"stopped"} while the service isn't running. Asking once a second
// is cheap (a local D-Bus call) and survives the service restarting.
int runWatch(QCoreApplication &app)
{
    QString last;
    auto tick = [&last] {
        QString json;
        QDBusMessage call = QDBusMessage::createMethodCall(QString::fromLatin1(crow::kThumbdService),
                                                           QString::fromLatin1(crow::kThumbdPath),
                                                           QString::fromLatin1(crow::kThumbdInterface),
                                                           QStringLiteral("Status"));
        call.setAutoStartService(false);
        const QDBusMessage reply = QDBusConnection::sessionBus().call(call, QDBus::Block, 3000);
        if (reply.type() == QDBusMessage::ReplyMessage && !reply.arguments().isEmpty())
            json = reply.arguments().constFirst().toString();
        else
            json = QStringLiteral("{\"state\":\"stopped\"}");
        if (json == last)
            return;
        last = json;
        QTextStream out(stdout);
        out << json << '\n';
        out.flush();
        std::fflush(stdout); // a pipe is block-buffered: push each line out now
    };
    tick();
    QTimer timer;
    QObject::connect(&timer, &QTimer::timeout, &app, tick);
    timer.start(1000);
    return app.exec();
}

int runService(QCoreApplication &app)
{
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        QTextStream(stderr) << "crow-thumbd: no session bus\n";
        return 1;
    }

    crow::Service service({});
    crow::DBusApi api(&service);
    if (!bus.registerObject(QString::fromLatin1(crow::kThumbdPath), &api,
                            QDBusConnection::ExportScriptableContents)) {
        QTextStream(stderr) << "crow-thumbd: could not register on the bus\n";
        return 1;
    }
    if (!bus.registerService(QString::fromLatin1(crow::kThumbdService))) {
        QTextStream(stderr) << "crow-thumbd: already running\n";
        return 0;
    }

    // SIGTERM/SIGINT end the event loop cleanly, via a pipe so nothing
    // unsafe runs inside the handler.
    if (::socketpair(AF_UNIX, SOCK_STREAM, 0, g_signalPipe) == 0) {
        auto *notifier = new QSocketNotifier(g_signalPipe[0], QSocketNotifier::Read, &app);
        QObject::connect(notifier, &QSocketNotifier::activated, &app, &QCoreApplication::quit);
        std::signal(SIGTERM, onSignal);
        std::signal(SIGINT, onSignal);
    }

    service.start();
    QTextStream(stderr) << "crow-thumbd " << QCoreApplication::applicationVersion() << " running; settings in "
                        << crow::locationsConfigPath() << '\n';
    const int code = app.exec();

    bus.unregisterService(QString::fromLatin1(crow::kThumbdService));
    if (!service.shutdown(3000)) {
        // A worker is stuck on a hung mount; don't wait for it.
        QTextStream(stderr) << "crow-thumbd: a job is stuck on unreachable storage; exiting anyway\n";
        ::_exit(code);
    }
    return code;
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("crow-thumbd"));
    QCoreApplication::setApplicationVersion(QStringLiteral(CROW_VERSION));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral(
        "Crow Files background thumbnail service. With no options, runs the service."));
    parser.addHelpOption();
    parser.addVersionOption();
    const QCommandLineOption status(QStringLiteral("status"), QStringLiteral("Show what the service is doing."));
    const QCommandLineOption statusJson(QStringLiteral("status-json"), QStringLiteral("The same, as JSON."));
    const QCommandLineOption pause(QStringLiteral("pause"), QStringLiteral("Pause background caching."));
    const QCommandLineOption resume(QStringLiteral("resume"), QStringLiteral("Resume background caching."));
    const QCommandLineOption watchJson(QStringLiteral("watch-json"),
        QStringLiteral("Print the status as JSON whenever it changes, until stopped."));
    const QCommandLineOption scanNow(QStringLiteral("scan-now"),
        QStringLiteral("Re-check every watched folder now, against the cache itself."));
    const QCommandLineOption classify(QStringLiteral("classify"),
        QStringLiteral("Say what kind of storage each PATH is on (local, nas or drive)."));
    const QCommandLineOption mounts(QStringLiteral("mounts"),
        QStringLiteral("List every mount that is not a local disk."));
    parser.addOptions({ status, statusJson, watchJson, pause, resume, scanNow, classify, mounts });
    parser.addPositionalArgument(QStringLiteral("paths"), QStringLiteral("Paths for --classify."),
                                 QStringLiteral("[PATH...]"));
    parser.process(app);

    QTextStream out(stdout);

    if (parser.isSet(status) || parser.isSet(statusJson)) {
        QString json;
        if (int rc = runClient(QStringLiteral("Status"), {}, &json))
            return rc;
        if (parser.isSet(statusJson))
            out << json << '\n';
        else
            printStatus(out, QJsonDocument::fromJson(json.toUtf8()).object());
        return 0;
    }
    if (parser.isSet(watchJson))
        return runWatch(app);
    if (parser.isSet(pause) || parser.isSet(resume)) {
        if (int rc = runClient(QStringLiteral("SetPaused"), { parser.isSet(pause) }, nullptr))
            return rc;
        out << (parser.isSet(pause) ? "Paused background caching.\n" : "Resumed background caching.\n");
        return 0;
    }
    if (parser.isSet(scanNow)) {
        if (int rc = runClient(QStringLiteral("ScanNow"), {}, nullptr))
            return rc;
        out << "Re-checking watched folders now.\n";
        return 0;
    }

    if (parser.isSet(classify) || parser.isSet(mounts)) {
        const crow::LocationDetector detector = crow::LocationDetector::fromSystem();
        if (parser.isSet(classify)) {
            const QStringList paths = parser.positionalArguments();
            if (paths.isEmpty()) {
                QTextStream(stderr) << "crow-thumbd: --classify needs at least one path\n";
                return 2;
            }
            for (const QString &raw : paths) {
                // Absolute without touching the file: stat() on a dead mount hangs.
                const QString path = raw.contains(QLatin1String("://")) ? raw : QFileInfo(raw).absoluteFilePath();
                const crow::LocationInfo info = detector.classify(path);
                out << path << '\n'
                    << "  kind:  " << crow::kindName(info.kind) << '\n'
                    << "  what:  " << info.description << '\n';
                if (!info.mountPoint.isEmpty())
                    out << "  mount: " << info.mountPoint << '\n';
            }
            return 0;
        }
        bool any = false;
        for (const crow::MountEntry &mount : detector.mounts()) {
            const crow::LocationInfo info = detector.classify(mount.mountPoint);
            // gvfs's FUSE root is one mount holding every share opened in
            // the file manager, each as a subfolder. Listing that root only
            // asks gvfsd what is connected; it does not touch the shares.
            if (mount.fsType == QLatin1String("fuse.gvfsd-fuse")) {
                const QStringList shares = QDir(mount.mountPoint).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
                for (const QString &share : shares) {
                    const QString path = mount.mountPoint + QLatin1Char('/') + share;
                    const crow::LocationInfo shareInfo = detector.classify(path);
                    any = true;
                    out << crow::kindName(shareInfo.kind).leftJustified(6) << path << "  ("
                        << shareInfo.description << ")\n";
                }
                continue;
            }
            if (info.kind == crow::LocationKind::Local)
                continue;
            any = true;
            out << crow::kindName(info.kind).leftJustified(6) << mount.mountPoint << "  (" << info.description
                << ")\n";
            if (mount.fsType == QLatin1String("fuse.rclone")) {
                const crow::MountAdvice advice = crow::checkRcloneMount(mount.mountPoint);
                if (!advice.found)
                    out << "      (couldn't find the rclone command for this mount to check its settings)\n";
                else if (advice.warnings.isEmpty())
                    out << "      settings look good for browsing and thumbnails\n";
                for (const QString &warning : advice.warnings)
                    out << "      WARNING: " << warning << '\n';
            }
        }
        if (!any)
            out << "No network or Drive mounts found.\n";
        return 0;
    }

    if (!parser.positionalArguments().isEmpty())
        parser.showHelp(2);
    return runService(app);
}
