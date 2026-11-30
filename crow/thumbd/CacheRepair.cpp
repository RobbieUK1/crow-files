#include "CacheRepair.h"

#include "ThumbnailProvider.h"

#include <QDir>
#include <QFile>
#include <QImage>

namespace crow {

namespace {

// Looks at the chunks before the pixel data without decoding anything.
bool needsRepair(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    const QByteArray head = file.read(64 * 1024);
    const qsizetype pixels = head.indexOf("IDAT");
    const QByteArray meta = pixels < 0 ? head : head.left(pixels);
    return meta.contains("zTXtThumb::URI") && meta.contains(QByteArray("tEXtSoftware\0omanta", 19));
}

} // namespace

CacheRepairResult repairPngText(const QString &thumbnailRoot)
{
    CacheRepairResult result;
    const QStringList dirs = { QStringLiteral("normal"), QStringLiteral("large"), QStringLiteral("x-large"),
                               QStringLiteral("xx-large"), QStringLiteral("fail/omanta") };
    for (const QString &name : dirs) {
        QDir dir(thumbnailRoot + QLatin1Char('/') + name);
        const QStringList files = dir.entryList({ QStringLiteral("*.png") }, QDir::Files);
        for (const QString &file : files) {
            const QString path = dir.filePath(file);
            ++result.checked;
            if (!needsRepair(path))
                continue;
            QImage image;
            if (image.load(path, "png") && ThumbnailCache::savePng(image, path))
                ++result.repaired;
            else
                ++result.failed;
        }
    }
    return result;
}

} // namespace crow
