#include "CrowControl.h"

#include "CrowPaths.h"
#include "GithubFeature.h"
#include "NetworkDrives.h"
#include "LocationsConfig.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>

#include <toml++/toml.hpp>

#include <functional>

namespace crow {

namespace {

constexpr const char *kBarWidgetId = "io.github.robbieuk1.crow-thumbnails";

QString tildePath(const QString &path)
{
    const QString home = QDir::homePath();
    if (path == home)
        return QStringLiteral("~");
    if (path.startsWith(home + QLatin1Char('/')))
        return QStringLiteral("~") + path.mid(home.size());
    return path;
}

QByteArray quoted(const QString &text)
{
    QString out;
    for (const QChar c : text) {
        if (c == QLatin1Char('"') || c == QLatin1Char('\\'))
            out += QLatin1Char('\\') + c;
        else if (c.unicode() < 0x20)
            out += QStringLiteral("\\u%1").arg(uint(c.unicode()), 4, 16, QLatin1Char('0'));
        else
            out += c;
    }
    return '"' + out.toUtf8() + '"';
}

bool isHeader(const QByteArray &line)
{
    return line.trimmed().startsWith('[');
}

bool isWatchHeader(const QByteArray &line)
{
    static const QRegularExpression re(QStringLiteral("^\\s*\\[\\[\\s*watch\\s*\\]\\]\\s*(#.*)?$"));
    return re.match(QString::fromUtf8(line)).hasMatch();
}

struct Block
{
    int start = -1; // the [[watch]] line
    int end = -1;   // one past its last line
};

// The [[watch]] block for `path` (compared with ~ expanded).
Block findWatch(const QList<QByteArray> &lines, const QString &path)
{
    const QString want = expandHome(path);
    for (int i = 0; i < lines.size(); ++i) {
        if (!isWatchHeader(lines.at(i)))
            continue;
        int end = i + 1;
        while (end < lines.size() && !isHeader(lines.at(end)))
            ++end;
        QByteArray body;
        for (int k = i + 1; k < end; ++k)
            body += lines.at(k) + '\n';
        try {
            const toml::table t = toml::parse(std::string_view(body.constData(), size_t(body.size())));
            if (const auto p = t["path"].value<std::string>())
                if (expandHome(QString::fromStdString(*p)) == want)
                    return { i, end };
        } catch (const toml::parse_error &) {
        }
    }
    return {};
}

bool check(const QByteArray &text, QString *error)
{
    LocationsConfig config;
    QString why;
    if (LocationsConfig::parse(text, &config, &why))
        return true;
    *error = QStringLiteral("The change would make locations.toml invalid (%1); nothing was changed.").arg(why);
    return false;
}

QByteArray joined(QList<QByteArray> lines)
{
    // No runs of blank lines left behind by a removal.
    QList<QByteArray> out;
    for (const QByteArray &l : lines) {
        if (l.trimmed().isEmpty() && !out.isEmpty() && out.last().trimmed().isEmpty())
            continue;
        out << l;
    }
    while (!out.isEmpty() && out.last().trimmed().isEmpty())
        out.removeLast();
    return out.join('\n') + '\n';
}

} // namespace

// ---- the text edits ---------------------------------------------------------

bool CrowControl::addWatchText(QByteArray &text, const QString &path, QString *error)
{
    const QString clean = expandHome(path.trimmed());
    if (!clean.startsWith(QLatin1Char('/'))) {
        *error = QStringLiteral("Give the folder's full path, like ~/Pictures.");
        return false;
    }
    if (findWatch(text.split('\n'), clean).start >= 0) {
        *error = QStringLiteral("%1 is already watched.").arg(tildePath(clean));
        return false;
    }
    QByteArray out = text;
    if (!out.isEmpty() && !out.endsWith('\n'))
        out += '\n';
    out += "\n[[watch]]\npath = " + quoted(tildePath(clean)) + '\n';
    if (!check(out, error))
        return false;
    text = out;
    return true;
}

bool CrowControl::removeWatchText(QByteArray &text, const QString &path, QString *error)
{
    QList<QByteArray> lines = text.split('\n');
    const Block b = findWatch(lines, path);
    if (b.start < 0) {
        *error = QStringLiteral("%1 isn't in locations.toml.").arg(tildePath(expandHome(path)));
        return false;
    }
    lines.erase(lines.begin() + b.start, lines.begin() + b.end);
    const QByteArray out = joined(lines);
    if (!check(out, error))
        return false;
    text = out;
    return true;
}

bool CrowControl::setWatchPausedText(QByteArray &text, const QString &path, bool paused, QString *error)
{
    QList<QByteArray> lines = text.split('\n');
    const Block b = findWatch(lines, path);
    if (b.start < 0) {
        *error = QStringLiteral("%1 isn't in locations.toml.").arg(tildePath(expandHome(path)));
        return false;
    }
    static const QRegularExpression pausedLine(QStringLiteral("^\\s*paused\\s*="));
    static const QRegularExpression pathLine(QStringLiteral("^\\s*path\\s*="));
    const QByteArray line = paused ? "paused = true" : "paused = false";
    int at = -1, pathAt = b.start;
    for (int i = b.start + 1; i < b.end; ++i) {
        const QString l = QString::fromUtf8(lines.at(i));
        if (pausedLine.match(l).hasMatch())
            at = i;
        if (pathLine.match(l).hasMatch())
            pathAt = i;
    }
    if (at >= 0)
        lines[at] = line;
    else
        lines.insert(pathAt + 1, line);
    const QByteArray out = lines.join('\n');
    if (!check(out, error))
        return false;
    text = out;
    return true;
}

bool CrowControl::setPausedText(QByteArray &text, bool paused, QString *error)
{
    QList<QByteArray> lines = text.split('\n');
    static const QRegularExpression pausedLine(QStringLiteral("^\\s*paused\\s*="));
    const QByteArray line = paused ? "paused = true" : "paused = false";
    int firstHeader = int(lines.size());
    for (int i = 0; i < lines.size(); ++i)
        if (isHeader(lines.at(i))) {
            firstHeader = i;
            break;
        }
    int at = -1;
    for (int i = 0; i < firstHeader; ++i)
        if (pausedLine.match(QString::fromUtf8(lines.at(i))).hasMatch())
            at = i;
    if (at >= 0)
        lines[at] = line;
    else
        lines.insert(0, line); // top-level keys go before any [section]
    const QByteArray out = lines.join('\n');
    if (!check(out, error))
        return false;
    text = out;
    return true;
}

// ---- the object ---------------------------------------------------------------

CrowControl &CrowControl::instance()
{
    // CROW_LOCATIONS_FILE: tests point it at a temp file, never the real one.
    static CrowControl *control = [] {
        const QString override = qEnvironmentVariable("CROW_LOCATIONS_FILE");
        return new CrowControl(override.isEmpty() ? locationsConfigPath() : override);
    }();
    return *control;
}

QObject *CrowControl::github() const
{
    return &GithubFeature::instance();
}

QObject *CrowControl::networkDrives() const
{
    return &NetworkDrives::instance();
}

CrowControl::CrowControl(const QString &locationsPath, QObject *parent)
    : QObject(parent)
    , m_path(locationsPath)
    , m_summary(QStringLiteral("Checking…"))
{
}

void CrowControl::setProblem(const QString &problem)
{
    if (problem == m_problem)
        return;
    m_problem = problem;
    Q_EMIT problemChanged();
}

QString CrowControl::edit(const std::function<bool(QByteArray &, QString *)> &change)
{
    // A few kB in the local config folder.
    QByteArray text;
    QFile in(m_path);
    if (in.open(QIODevice::ReadOnly))
        text = in.readAll();
    else if (QFile::exists(m_path)) {
        setProblem(QStringLiteral("Couldn't read %1.").arg(m_path));
        return m_problem;
    } else {
        text = LocationsConfig::templateText();
    }
    QString error;
    if (!change(text, &error)) {
        setProblem(error);
        return error;
    }
    QDir().mkpath(QFileInfo(m_path).absolutePath());
    QSaveFile out(m_path);
    if (!out.open(QIODevice::WriteOnly) || out.write(text) != text.size() || !out.commit()) {
        setProblem(QStringLiteral("Couldn't write %1: %2").arg(m_path, out.errorString()));
        return m_problem;
    }
    setProblem(QString());
    Q_EMIT statusChanged(); // the watches come from the file
    QTimer::singleShot(600, this, &CrowControl::refresh); // the service rereads it
    return {};
}

QString CrowControl::addWatch(const QString &path)
{
    return edit([&](QByteArray &t, QString *e) { return addWatchText(t, path, e); });
}

QString CrowControl::removeWatch(const QString &path)
{
    return edit([&](QByteArray &t, QString *e) { return removeWatchText(t, path, e); });
}

QString CrowControl::setWatchPaused(const QString &path, bool paused)
{
    return edit([&](QByteArray &t, QString *e) { return setWatchPausedText(t, path, paused, e); });
}

void CrowControl::setPaused(bool paused)
{
    edit([&](QByteArray &t, QString *e) { return setPausedText(t, paused, e); });
}

QVariantList CrowControl::watches() const
{
    QVariantList out;
    QFile file(m_path);
    LocationsConfig config;
    QString error;
    if (!file.open(QIODevice::ReadOnly) || !LocationsConfig::parse(file.read(1024 * 1024), &config, &error))
        return out;
    for (const WatchedFolder &w : config.watches) {
        QVariantMap m { { QStringLiteral("path"), w.path }, { QStringLiteral("display"), tildePath(w.path) },
                        { QStringLiteral("paused"), w.paused }, { QStringLiteral("files"), -1 },
                        { QStringLiteral("queued"), 0 }, { QStringLiteral("offline"), false } };
        for (const QVariant &v : m_serviceWatches) {
            const QVariantMap s = v.toMap();
            if (s.value(QStringLiteral("path")).toString() == w.path) {
                m.insert(QStringLiteral("files"), s.value(QStringLiteral("files"), -1));
                m.insert(QStringLiteral("queued"), s.value(QStringLiteral("queued"), 0));
                m.insert(QStringLiteral("offline"), s.value(QStringLiteral("offline"), false));
            }
        }
        out << m;
    }
    return out;
}

void CrowControl::refresh()
{
    if (m_asking)
        return;
    m_asking = true;
    QDBusMessage call = QDBusMessage::createMethodCall(QString::fromLatin1(kThumbdService), QString::fromLatin1(kThumbdPath),
                                                       QString::fromLatin1(kThumbdInterface), QStringLiteral("Status"));
    auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(call, 4000), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *w) {
        w->deleteLater();
        m_asking = false;
        const QDBusPendingReply<QString> reply = *w;
        if (reply.isError()) {
            m_running = false;
            m_paused = false;
            m_serviceWatches.clear();
            m_summary = QStringLiteral("Not running");
            Q_EMIT statusChanged();
            return;
        }
        applyStatus(reply.value().toUtf8());
    });
}

void CrowControl::applyStatus(const QByteArray &json)
{
    const QJsonObject o = QJsonDocument::fromJson(json).object();
    m_running = true;
    m_paused = o.value(QStringLiteral("paused")).toBool();
    const int queued = o.value(QStringLiteral("queued")).toInt();
    m_serviceWatches = o.value(QStringLiteral("watches")).toArray().toVariantList();
    if (m_paused)
        m_summary = QStringLiteral("Paused");
    else if (queued > 0)
        m_summary = QStringLiteral("Making thumbnails: %1 waiting").arg(queued);
    else
        m_summary = QStringLiteral("Running, all caught up");
    Q_EMIT statusChanged();
}

void CrowControl::scanNow()
{
    QDBusMessage call = QDBusMessage::createMethodCall(QString::fromLatin1(kThumbdService), QString::fromLatin1(kThumbdPath),
                                                       QString::fromLatin1(kThumbdInterface), QStringLiteral("ScanNow"));
    QDBusConnection::sessionBus().asyncCall(call, 4000);
    QTimer::singleShot(800, this, &CrowControl::refresh);
}

// ---- the bar widget -------------------------------------------------------------

bool CrowControl::barAvailable() const
{
    // Tests and the sandbox point at their own locations file: they never
    // touch the real bar.
    if (!qEnvironmentVariableIsEmpty("CROW_LOCATIONS_FILE"))
        return false;
    return !QStandardPaths::findExecutable(QStringLiteral("omarchy")).isEmpty()
        && !QStandardPaths::findExecutable(QStringLiteral("crow-files-bar")).isEmpty();
}

bool CrowControl::barWidget() const
{
    // ~/.config/omarchy/shell.json: a few kB, local.
    QFile file(QDir::homePath() + QStringLiteral("/.config/omarchy/shell.json"));
    if (!file.open(QIODevice::ReadOnly))
        return false;
    const QJsonObject layout = QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("bar"))
                                   .toObject().value(QStringLiteral("layout")).toObject();
    for (const QJsonValue &section : layout)
        for (const QJsonValue &w : section.toArray())
            if (w.toObject().value(QStringLiteral("id")).toString() == QLatin1String(kBarWidgetId))
                return true;
    return false;
}

void CrowControl::setBarWidget(bool on)
{
    if (m_barProcess || on == barWidget())
        return;
    m_barProcess = new QProcess(this);
    m_barProcess->setProgram(QStringLiteral("crow-files-bar"));
    m_barProcess->setArguments({ on ? QStringLiteral("install") : QStringLiteral("remove") });
    connect(m_barProcess, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        const QString err = QString::fromUtf8(m_barProcess->readAllStandardError()).trimmed();
        m_barProcess->deleteLater();
        m_barProcess = nullptr;
        if (status != QProcess::NormalExit || code != 0)
            setProblem(err.isEmpty() ? QStringLiteral("Changing the bar didn't work.") : err);
        else
            setProblem(QString());
        Q_EMIT barChanged();
    });
    connect(m_barProcess, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart)
            return;
        m_barProcess->deleteLater();
        m_barProcess = nullptr;
        setProblem(QStringLiteral("crow-files-bar couldn't be started."));
        Q_EMIT barChanged();
    });
    m_barProcess->start();
    Q_EMIT barChanged();
}

QString CrowControl::version()
{
#ifdef CROW_VERSION
    return QStringLiteral(CROW_VERSION);
#else
    return {};
#endif
}

QString CrowControl::build()
{
#if defined(CROW_BUILD) && defined(CROW_COMMIT)
    const QString number = QStringLiteral(CROW_BUILD), commit = QStringLiteral(CROW_COMMIT);
    if (number.isEmpty())
        return {};
    return commit.isEmpty() ? tr("build %1").arg(number) : tr("build %1 · %2").arg(number, commit);
#else
    return {};
#endif
}

} // namespace crow
