#include "Renderer.h"

#include "EmbeddedPreview.h"
#include "ThumbnailProvider.h" // omanta's ThumbnailCache

#include <QFileInfo>

#include <gio/gio.h>

namespace crow {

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

    const QString mime = ThumbnailCache::contentTypeOf(request.path);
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

    QStringList sources;
    auto storeFrom = [&](const QImage &image, int bucket) {
        QImage scaled = image;
        if (scaled.width() > bucket || scaled.height() > bucket)
            scaled = image.scaled(bucket, bucket, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        ThumbnailCache::store(request.path, bucket, scaled, version);
        result.buckets.append(bucket);
        missing.removeOne(bucket);
    };
    auto changedSince = [&] { return ThumbnailCache::Version::of(request.path) != version; };

    // Source 3: previews already inside the file, read without the picture data.
    std::unique_ptr<EmbeddedPreviews> previews;
    if (isImage && EmbeddedPreviews::mayHavePreviews(mime)) {
        previews = std::make_unique<EmbeddedPreviews>(request.path);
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
