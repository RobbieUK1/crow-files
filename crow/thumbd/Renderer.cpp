#include "Renderer.h"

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
    if (mime.startsWith(QLatin1String("image/")))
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
    const bool isImage = mime.startsWith(QLatin1String("image/"));
    if (mime.isEmpty()) {
        result.outcome = O::Error;
        result.detail = QStringLiteral("could not read the file type");
        return result;
    }
    if (!isImage && !ThumbnailCache::canHandle(mime)) {
        result.outcome = O::Skipped;
        result.detail = QStringLiteral("no thumbnailer for %1").arg(mime);
        return result;
    }
    // The size limit guards the in-process image decode, which reads the
    // whole file. External thumbnailers (video, PDF) read only what they need.
    if (isImage && request.maxDecodeBytes > 0 && version.size > request.maxDecodeBytes) {
        result.outcome = O::Skipped;
        result.detail = QStringLiteral("larger than the %1 MB limit for this location")
                            .arg(request.maxDecodeBytes / (1024 * 1024));
        return result;
    }

    // Source 4: full decode, once, at the largest size wanted; the smaller
    // sizes are scaled from it.
    const int largest = missing.last();
    const QImage image = ThumbnailCache::render(request.path, mime, largest);

    // Saved over while we read it? Then this picture belongs to neither
    // version; leave it for the next pass.
    if (ThumbnailCache::Version::of(request.path) != version) {
        result.outcome = O::Error;
        result.detail = QStringLiteral("file changed while reading");
        return result;
    }
    if (image.isNull()) {
        ThumbnailCache::markFailed(request.path, version);
        result.outcome = O::Failed;
        result.detail = QStringLiteral("could not decode");
        return result;
    }

    for (int bucket : std::as_const(missing)) {
        QImage scaled = image;
        if (scaled.width() > bucket || scaled.height() > bucket)
            scaled = image.scaled(bucket, bucket, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        ThumbnailCache::store(request.path, bucket, scaled, version);
        result.buckets.append(bucket);
    }
    std::sort(result.buckets.begin(), result.buckets.end());
    result.outcome = O::Made;
    result.source = QStringLiteral("decode");
    return result;
}

} // namespace crow
