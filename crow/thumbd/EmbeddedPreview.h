#pragma once

// crow-files: source 3, "an embedded preview from a partial read" (spec:
// "Sources, cheapest first").
//
//  - Photos and RAW files: the previews stored inside them (the EXIF
//    thumbnail of a JPEG/HEIC/TIFF, the large JPEG preview inside a RAW),
//    read with exiv2. exiv2 reads a JPEG's header segments and maps TIFF-
//    based RAWs, so only the parts holding metadata and the preview itself
//    are fetched from storage, not the picture data.
//  - Audio files: the cover art in an MP3 (ID3v2), FLAC or M4A tag, read by
//    hand from the tag alone.

#include <QImage>
#include <QList>
#include <QSize>
#include <QString>

#include <memory>

namespace crow {

// Call once from the main thread before any worker uses exiv2.
void initEmbeddedPreviews();

class EmbeddedPreviews
{
    enum class Exiv2Open { File, Memory };

public:
    explicit EmbeddedPreviews(const QString &path);
    // `head` is the start of the file, already read. JPEG metadata always
    // sits at the start, so a JPEG is handled from it with no further read;
    // other formats (RAW previews live mid-file) go back to the file when
    // the head isn't enough.
    EmbeddedPreviews(const QString &path, const QByteArray &head, qint64 fileSize);
    ~EmbeddedPreviews();

    bool isEmpty() const { return m_sizes.isEmpty(); }
    QList<QSize> sizes() const { return m_sizes; } // smallest first, as stored (before rotation)

    // The smallest preview whose longer edge is at least `minEdge`, rotated
    // upright. Null if none is big enough (or it won't decode).
    QImage atLeast(int minEdge);
    // The biggest preview there is, rotated upright.
    QImage largest();

    // Whether it is worth looking inside files of this content type.
    static bool mayHavePreviews(const QString &mimeType);

private:
    QImage load(int index);
    bool openFrom(Exiv2Open how, const QString &path, const QByteArray &head);

    struct Private;
    std::unique_ptr<Private> d;
    QList<QSize> m_sizes;
};

// Cover art from an audio file's tags, or a null image.
QImage audioCoverArt(const QString &path);
bool mayHaveCoverArt(const QString &mimeType);

} // namespace crow
