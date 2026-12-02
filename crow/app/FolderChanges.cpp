#include "FolderChanges.h"

#include "LocationDetector.h"

#include <QDir>

namespace crow {

FolderChanges &FolderChanges::instance()
{
    static FolderChanges changes;
    return changes;
}

QStringList FolderChanges::touchedPaths(const FileOperationRequest &request, const FileOperationResult &result)
{
    QStringList paths = request.sources + result.sources + result.produced;
    paths << request.destination; // a folder, or a new name (dropped below)
    for (const TransferEntry &t : result.transfers + request.transfers)
        paths << t.source << t.destination;
    for (const CreatedEntry &c : result.created + request.created)
        paths << c.path;
    QStringList out;
    for (const QString &path : std::as_const(paths))
        if (path.startsWith(QLatin1Char('/')))
            out << QDir::cleanPath(path);
    out.removeDuplicates();
    return out;
}

void FolderChanges::announce(const QStringList &paths)
{
    if (paths.isEmpty())
        return;
    // Local reads only: shortcuts are followed up to a network mount, never
    // inside one.
    const LocationDetector detector = LocationDetector::fromSystem();
    QStringList all = paths;
    for (const QString &path : paths)
        all << detector.followLocalLinks(path);
    all.removeDuplicates();
    Q_EMIT touched(all);
}

} // namespace crow

#include "moc_FolderChanges.cpp"
