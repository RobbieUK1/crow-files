#include "Crawler.h"

#include "Renderer.h"

#include <QDir>
#include <QFileInfo>

namespace crow {

CrawlResult crawl(const QString &root, bool recursive, const std::shared_ptr<std::atomic<bool>> &cancel,
                  const std::function<void(QList<FoundFile>)> &onBatch, int batchSize)
{
    CrawlResult result;
    result.root = root;

    const QFileInfo rootInfo(root);
    if (!rootInfo.exists()) {
        result.error = QStringLiteral("folder not found or not reachable");
        return result;
    }
    if (!rootInfo.isDir()) {
        result.error = QStringLiteral("not a folder");
        return result;
    }

    QList<FoundFile> batch;
    QStringList pending { QDir::cleanPath(root) };
    // Breadth-first by hand rather than QDirIterator::Subdirectories, so each
    // folder can be recorded and hidden folders pruned before descending.
    while (!pending.isEmpty()) {
        if (cancel && *cancel) {
            result.cancelled = true;
            break;
        }
        const QString folder = pending.takeFirst();
        result.folders.append(folder);

        const QDir dir(folder);
        const QFileInfoList entries = dir.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot
                                                        | QDir::NoSymLinks, QDir::Name);
        if (entries.isEmpty() && !dir.exists() && folder == result.root) {
            result.error = QStringLiteral("folder not readable");
            break;
        }
        for (const QFileInfo &entry : entries) {
            if (entry.fileName().startsWith(QLatin1Char('.')))
                continue;
            if (entry.isDir()) {
                if (recursive)
                    pending.append(entry.absoluteFilePath());
                else
                    result.notWalked.append(entry.absoluteFilePath());
                continue;
            }
            if (!looksThumbnailable(entry.fileName()))
                continue;
            batch.append({ entry.absoluteFilePath(), entry.lastModified().toMSecsSinceEpoch(), entry.size() });
            ++result.files;
            if (batch.size() >= batchSize) {
                onBatch(std::move(batch));
                batch = {};
            }
        }
    }
    if (!batch.isEmpty())
        onBatch(std::move(batch));
    return result;
}

} // namespace crow
