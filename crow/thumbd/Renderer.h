#pragma once

// crow-files: makes one file's thumbnails (spec: "Sources, cheapest first").
// Runs on a worker thread: it may block on slow storage for as long as it
// likes without holding up the service.
//
// Sources in order: 1 (valid cache entry), 2 (Google Drive's own thumbnail,
// for Drive files: the file itself is never read), 3 (embedded preview or
// cover art, from a partial read) and 4 (full decode, through omanta's
// ThumbnailCache).

#include "LocationDetector.h"

#include <QList>
#include <QString>

namespace crow {

struct RenderRequest
{
    QString path;
    LocationKind kind = LocationKind::Local;
    QList<int> buckets;        // ascending
    qint64 maxDecodeBytes = 0; // 0 = no limit
    // Google Drive files mounted by rclone: the remote and the path inside it.
    QString driveRemote;
    QString drivePath;
};

struct RenderResult
{
    enum class Outcome {
        Made,        // new thumbnails written
        Cached,      // every size wanted was already valid in the cache
        Failed,      // can't be thumbnailed; don't retry until it changes
        Error,       // couldn't read it right now; retry later
        Skipped,     // unsupported type or over the size limit
        Gone,        // no longer exists
    };
    QString path;
    Outcome outcome = Outcome::Error;
    qint64 mtimeMs = -1;
    qint64 size = -1;
    QList<int> buckets; // sizes now valid in the cache
    QString source;     // "cache", "drive", "embedded", "cover art", "decode", or a mix
    QString detail;
};

QString outcomeName(RenderResult::Outcome outcome);

// Is this file name worth queueing? Decided from the name alone (no read),
// so crawling a slow share stays cheap. The renderer checks the real
// content type before decoding.
bool looksThumbnailable(const QString &fileName);

RenderResult render(const RenderRequest &request);

} // namespace crow
