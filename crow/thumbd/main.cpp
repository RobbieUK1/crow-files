// crow-files: crow-thumbd, the background thumbnail service (spec: "Thumbnail
// service"). Phase 1 step 1 only has the diagnostic commands; the service
// itself arrives in step 2.

#include "LocationDetector.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QTextStream>

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("crow-thumbd"));
    QCoreApplication::setApplicationVersion(QStringLiteral(CROW_VERSION));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Crow Files background thumbnail service."));
    parser.addHelpOption();
    parser.addVersionOption();
    const QCommandLineOption classify(QStringLiteral("classify"),
        QStringLiteral("Say what kind of storage each PATH is on (local, nas or drive)."));
    const QCommandLineOption mounts(QStringLiteral("mounts"),
        QStringLiteral("List every mount that is not a local disk."));
    parser.addOption(classify);
    parser.addOption(mounts);
    parser.addPositionalArgument(QStringLiteral("paths"), QStringLiteral("Paths for --classify."),
                                 QStringLiteral("[PATH...]"));
    parser.process(app);

    QTextStream out(stdout);
    const crow::LocationDetector detector = crow::LocationDetector::fromSystem();

    if (parser.isSet(classify)) {
        const QStringList paths = parser.positionalArguments();
        if (paths.isEmpty()) {
            QTextStream(stderr) << "crow-thumbd: --classify needs at least one path\n";
            return 2;
        }
        for (const QString &raw : paths) {
            // Absolute without touching the file: stat() on a dead mount hangs.
            const QString path = raw.contains(QLatin1String("://"))
                ? raw : QFileInfo(raw).absoluteFilePath();
            const crow::LocationInfo info = detector.classify(path);
            out << path << '\n'
                << "  kind:  " << crow::kindName(info.kind) << '\n'
                << "  what:  " << info.description << '\n';
            if (!info.mountPoint.isEmpty())
                out << "  mount: " << info.mountPoint << '\n';
        }
        return 0;
    }

    if (parser.isSet(mounts)) {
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
                    out << crow::kindName(shareInfo.kind).leftJustified(6) << path
                        << "  (" << shareInfo.description << ")\n";
                }
                continue;
            }
            if (info.kind == crow::LocationKind::Local)
                continue;
            any = true;
            out << crow::kindName(info.kind).leftJustified(6) << mount.mountPoint
                << "  (" << info.description << ")\n";
        }
        if (!any)
            out << "No network or Drive mounts found.\n";
        return 0;
    }

    parser.showHelp(1);
}
