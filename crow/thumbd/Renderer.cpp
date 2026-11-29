#include "Renderer.h"

#include "DriveSource.h"
#include "EmbeddedPreview.h"
#include "ThumbnailProvider.h" // omanta's ThumbnailCache

#include <QFile>
#include <QFileInfo>

#include <gio/gio.h>

namespace crow {

namespace {

// Enough for a JPEG's metadata and EXIF preview (at most 64 KB by the
// standard) and the header of most other formats, and the same as the
// kernel's usual read-ahead, so it costs one round trip.
constexpr qint64 kHeadBytes = 128 * 1024;

// The same answer g_file_query_info gives for a local file (name, then
// the first bytes), without opening it again.
QString sniffType(const QString &path, const QByteArray &head)
{
    const QByteArray name = QFile::encodeName(QFileInfo(path).fileName());
    gboolean uncertain = FALSE;
    char *type = g_content_type_guess(name.constData(), reinterpret_cast<const guchar *>(head.constData()),
                                      gsize(head.size()), &uncertain);
    QString mime = QString::fromUtf8(type);
    g_free(type);
    if (mime == QLatin1String("application/x-zerosize") && !head.isEmpty())
        mime.clear();
    return mime;
}

} // namespace

QString outcomeName(RenderResult::Outcome outcome)
{
    using O = RenderResult::Outcome;
    switch (outcome) {
    case O::Made: return QStringLiteral("made");
    case O::Cached: return QStringLiteral("cached");
    case O::Failed: return QStringLiteral("failed");
    case O::Error: return QStringLiteral("error");
    case O::Skipped: return QStringLiteral("skipped");
    case O::Gone: return QStringLiteral("gone");
    }
    return {};
}

bool looksThumbnailable(const QString &fileName)
{
    const QByteArray name = QFile::encodeName(fileName);
    gboolean uncertain = FALSE;
    char *type = g_content_type_guess(name.constData(), nullptr, 0, &uncertain);
    const QString mime = QString::fromUtf8(type);
    g_free(type);
    if (mime.startsWith(QLatin1String("image/")) || mayHaveCoverArt(mime))
        return true;
    return ThumbnailCache::canHandle(mime);
}

RenderResult render(const RenderRequest &request)
{
    using O = RenderResult::Outcome;
    RenderResult result;
    result.path = request.path;

    const QFileInfo info(request.path);
    if (!info.exists()) {
        // On a network mount "not there" can also mean "can't reach it";
        // the folder-level check (step 5) tells those apart.
        result.outcome = O::Gone;
        return result;
    }
    if (!info.isFile()) {
        result.outcome = O::Skipped;
        result.detail = QStringLiteral("not a regular file");
        return result;
    }

    const ThumbnailCache::Version version = ThumbnailCache::Version::of(request.path);
    result.mtimeMs = version.modifiedMSecs;
    result.size = version.size;

    // Source 1: already in the shared cache (ours or another app's).
    QList<int> missing;
    for (int bucket : request.buckets) {
        if (ThumbnailCache::loadValid(request.path, bucket).isNull())
            missing.append(bucket);
        else
            result.buckets.append(bucket);
    }
    if (missing.isEmpty()) {
        result.outcome = O::Cached;
        result.source = QStringLiteral("cache");
        return result;
    }

    if (ThumbnailCache::hasFailed(request.path)) {
        result.outcome = O::Failed;
        result.detail = QStringLiteral("failed before (fail marker)");
        return result;
    }

    QStringList sources;
    auto changedSince = [&] { return ThumbnailCache::Version::of(request.path) != version; };

    // Source 2: Google Drive's own thumbnail. Nothing is read from the
    // mount, so this is by far the cheapest for Drive files.
    if (!request.driveRemote.isEmpty()) {
        const auto account = DriveAccount::forRemote(request.driveRemote);
        DriveFile file;
        QString error;
        DriveAccount::Status status = account->lookup(request.drivePath, &file, &error);
        // rclone shows Drive's modified time as the file's; if they differ,
        // our listing is out of date (or the upload isn't finished).
        if (status == DriveAccount::Status::Ok && file.modified.isValid()
            && qAbs(file.modified.toMSecsSinceEpoch() - version.modifiedMSecs) > 1000) {
            account->invalidateFolderOf(request.drivePath);
            status = account->lookup(request.drivePath, &file, &error);
            if (status == DriveAccount::Status::Ok
                && qAbs(file.modified.toMSecsSinceEpoch() - version.modifiedMSecs) > 1000)
                status = DriveAccount::Status::NotFound;
        }
        if (status == DriveAccount::Status::Ok && file.hasThumbnail) {
            QImage image;
            status = account->thumbnail(file, missing.last(), &image, &error);
            if (status == DriveAccount::Status::Ok) {
                for (int bucket : QList<int>(missing)) {
                    QImage scaled = image;
                    if (scaled.width() > bucket || scaled.height() > bucket)
                        scaled = image.scaled(bucket, bucket, Qt::KeepAspectRatio, Qt::SmoothTransformation);
                    ThumbnailCache::store(request.path, bucket, scaled, version);
                    result.buckets.append(bucket);
                    missing.removeOne(bucket);
                }
                sources << QStringLiteral("drive");
            }
        }
        if (status == DriveAccount::Status::RateLimited || status == DriveAccount::Status::Failed) {
            // Don't download whole files because Google is busy or the
            // network blinked: try again later.
            result.outcome = O::Error;
            result.detail = QStringLiteral("Google Drive: %1").arg(error);
            return result;
        }
        if (missing.isEmpty()) {
            std::sort(result.buckets.begin(), result.buckets.end());
            result.outcome = O::Made;
            result.source = sources.join(QStringLiteral(" + "));
            return result;
        }
        // Otherwise (not signed in, not on Drive yet, no thumbnail there):
        // fall back to reading the file.
    }

    // One read of the start of the file serves both the type check and,
    // for most photos, the embedded preview: on slow storage every separate
    // open costs a round trip, often more than the bytes themselves.
    QByteArray head;
    {
        QFile file(request.path);
        if (!file.open(QIODevice::ReadOnly)) {
            result.outcome = O::Error;
            result.detail = QStringLiteral("could not open: %1").arg(file.errorString());
            return result;
        }
        head = file.read(kHeadBytes);
    }
    const QString mime = sniffType(request.path, head);
    if (mime.isEmpty()) {
        result.outcome = O::Error;
        result.detail = QStringLiteral("could not read the file type");
        return result;
    }
    const bool isImage = mime.startsWith(QLatin1String("image/"));
    const bool hasThumbnailer = ThumbnailCache::canHandle(mime);
    const bool isAudio = mayHaveCoverArt(mime);
    if (!isImage && !hasThumbnailer && !isAudio) {
        result.outcome = O::Skipped;
        result.detail = QStringLiteral("no thumbnailer for %1").arg(mime);
        return result;
    }

    auto storeFrom = [&](const QImage &image, int bucket) {
        QImage scaled = image;
        if (scaled.width() > bucket || scaled.height() > bucket)
            scaled = image.scaled(bucket, bucket, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        ThumbnailCache::store(request.path, bucket, scaled, version);
        result.buckets.append(bucket);
        missing.removeOne(bucket);
    };
    // Source 3: previews already inside the file, read without the picture data.
    std::unique_ptr<EmbeddedPreviews> previews;
    if (isImage && EmbeddedPreviews::mayHavePreviews(mime)) {
        previews = std::make_unique<EmbeddedPreviews>(request.path, head, version.size);
        for (int bucket : QList<int>(missing)) {
            const QImage image = previews->atLeast(bucket);
            if (!image.isNull())
                storeFrom(image, bucket);
        }
        if (!result.buckets.isEmpty())
            sources << QStringLiteral("embedded");
    } else if (isAudio) {
        const QImage cover = audioCoverArt(request.path);
        if (!cover.isNull()) {
            for (int bucket : QList<int>(missing))
                storeFrom(cover, bucket);
            sources << QStringLiteral("cover art");
        }
    }
    if (changedSince()) {
        result.outcome = O::Error;
        result.detail = QStringLiteral("file changed while reading");
        return result;
    }

    if (!missing.isEmpty()) {
        // Source 4: full decode, once, at the largest size still wanted; the
        // smaller sizes are scaled from it. The size limit guards only the
        // in-process image decode, which reads the whole file: external
        // thumbnailers (video, PDF) read just what they need.
        const bool tooBig = isImage && request.maxDecodeBytes > 0 && version.size > request.maxDecodeBytes;
        const bool canDecode = isImage || hasThumbnailer;
        QImage image;
        if (canDecode && !tooBig)
            image = ThumbnailCache::render(request.path, mime, missing.last());
        if (changedSince()) {
            result.outcome = O::Error;
            result.detail = QStringLiteral("file changed while reading");
            return result;
        }
        if (!image.isNull()) {
            for (int bucket : QList<int>(missing))
                storeFrom(image, bucket);
            sources << QStringLiteral("decode");
        } else if (previews && !previews->isEmpty()) {
            // Better a small sharp preview than nothing: the spec allows a
            // thumbnail smaller than its size bucket.
            const QImage best = previews->largest();
            if (!best.isNull()) {
                for (int bucket : QList<int>(missing))
                    storeFrom(best, bucket);
                sources << QStringLiteral("embedded (small)");
            }
        }

        if (result.buckets.isEmpty()) {
            if (tooBig) {
                result.outcome = O::Skipped;
                result.detail = QStringLiteral("larger than the %1 MB limit for this location, and no preview inside")
                                    .arg(request.maxDecodeBytes / (1024 * 1024));
            } else if (isAudio) {
                // Most music has no picture; that's not a failure.
                result.outcome = O::Skipped;
                result.detail = QStringLiteral("no cover art");
            } else {
                ThumbnailCache::markFailed(request.path, version);
                result.outcome = O::Failed;
                result.detail = QStringLiteral("could not decode");
            }
            return result;
        }
    }

    result.source = sources.join(QStringLiteral(" + "));
    std::sort(result.buckets.begin(), result.buckets.end());
    result.outcome = O::Made;
    return result;
}

} // namespace crow
