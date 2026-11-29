#pragma once

// crow-files: walks a folder on a worker thread and reports the files worth
// thumbnailing, in batches, so the service's main thread never lists a slow
// share itself.

#include <QList>
#include <QString>
#include <QStringList>

#include <atomic>
#include <functional>
#include <memory>

namespace crow {

struct FoundFile
{
    QString path;
    qint64 mtimeMs = 0;
    qint64 size = 0;
};

struct CrawlResult
{
    QString root;
    int files = 0;          // thumbnailable files seen
    QStringList folders;    // every folder walked (for local change watching)
    QStringList notWalked;  // subfolders seen but not entered (non-recursive crawl)
    QString error;          // empty on success
    bool cancelled = false;
};

// Calls onBatch (from the crawling thread) every `batchSize` files and once
// at the end. Hidden files and folders are skipped, as are the thumbnail
// cache and trash.
CrawlResult crawl(const QString &root, bool recursive, const std::shared_ptr<std::atomic<bool>> &cancel,
                  const std::function<void(QList<FoundFile>)> &onBatch, int batchSize = 200);

} // namespace crow
