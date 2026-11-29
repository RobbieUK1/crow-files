#include "EmbeddedPreview.h"

#include <QFile>
#include <QtEndian>

#include <exiv2/exiv2.hpp>

#include <mutex>

namespace crow {

// --- exiv2 previews ------------------------------------------------------

void initEmbeddedPreviews()
{
    static std::once_flag once;
    std::call_once(once, [] {
        // exiv2's XMP parser must be set up once before threads use it.
        Exiv2::XmpParser::initialize();
        Exiv2::enableBMFF(true); // HEIC/AVIF/CR3
        // Odd or damaged files are normal here; don't fill the journal.
        Exiv2::LogMsg::setLevel(Exiv2::LogMsg::mute);
    });
}

struct EmbeddedPreviews::Private
{
    Exiv2::Image::UniquePtr image;
    std::unique_ptr<Exiv2::PreviewManager> manager;
    Exiv2::PreviewPropertiesList properties;
    int orientation = 1;
};

bool EmbeddedPreviews::mayHavePreviews(const QString &mimeType)
{
    if (!mimeType.startsWith(QLatin1String("image/")))
        return false;
    // Formats that never carry a preview: decoding them is the only way.
    static const QStringList none {
        QStringLiteral("image/png"), QStringLiteral("image/gif"), QStringLiteral("image/svg+xml"),
        QStringLiteral("image/bmp"), QStringLiteral("image/x-bmp"), QStringLiteral("image/x-icon"),
        QStringLiteral("image/vnd.microsoft.icon"), QStringLiteral("image/webp"),
        QStringLiteral("image/x-portable-pixmap"), QStringLiteral("image/x-xcf"),
    };
    return !none.contains(mimeType);
}

EmbeddedPreviews::EmbeddedPreviews(const QString &path)
    : d(std::make_unique<Private>())
{
    initEmbeddedPreviews();
    openFrom(Exiv2Open::File, path, {});
}

EmbeddedPreviews::EmbeddedPreviews(const QString &path, const QByteArray &head, qint64 fileSize)
    : d(std::make_unique<Private>())
{
    initEmbeddedPreviews();
    const bool wholeFile = fileSize >= 0 && head.size() >= fileSize;
    const bool isJpeg = head.startsWith("\xff\xd8\xff");
    if (!head.isEmpty() && openFrom(Exiv2Open::Memory, path, head) && (!isEmpty() || isJpeg || wholeFile))
        return;
    if (!wholeFile)
        openFrom(Exiv2Open::File, path, {});
}

bool EmbeddedPreviews::openFrom(Exiv2Open how, const QString &path, const QByteArray &head)
{
    d = std::make_unique<Private>();
    m_sizes.clear();
    try {
        if (how == Exiv2Open::Memory) {
            // exiv2 copies the bytes, so `head` needn't outlive this.
            d->image = Exiv2::ImageFactory::open(reinterpret_cast<const Exiv2::byte *>(head.constData()),
                                                 size_t(head.size()));
        } else {
            d->image = Exiv2::ImageFactory::open(QFile::encodeName(path).toStdString());
        }
        if (!d->image)
            return false;
        d->image->readMetadata();

        const Exiv2::ExifData &exif = d->image->exifData();
        auto it = exif.findKey(Exiv2::ExifKey("Exif.Image.Orientation"));
        if (it != exif.end() && it->count() > 0)
            d->orientation = int(it->toInt64());

        d->manager = std::make_unique<Exiv2::PreviewManager>(*d->image);
        d->properties = d->manager->getPreviewProperties(); // smallest first
        for (const auto &p : d->properties)
            m_sizes.append(QSize(int(p.width_), int(p.height_)));
        return true;
    } catch (const std::exception &) {
        // Not a format exiv2 knows, damaged, or (from memory) cut short.
        d = std::make_unique<Private>();
        m_sizes.clear();
        return false;
    }
}

EmbeddedPreviews::~EmbeddedPreviews() = default;

QImage EmbeddedPreviews::load(int index)
{
    if (index < 0 || index >= int(d->properties.size()) || !d->manager)
        return {};
    QImage image;
    try {
        const Exiv2::PreviewImage preview = d->manager->getPreviewImage(d->properties[size_t(index)]);
        image = QImage::fromData(reinterpret_cast<const uchar *>(preview.pData()), int(preview.size()));
    } catch (const std::exception &) {
        return {};
    }
    if (image.isNull())
        return {};

    // Embedded previews are stored as the sensor saw them; the file's
    // orientation tag says how to turn them upright.
    QTransform t;
    bool mirror = false;
    switch (d->orientation) {
    case 2: mirror = true; break;
    case 3: t.rotate(180); break;
    case 4: t.rotate(180); mirror = true; break;
    case 5: t.rotate(90); mirror = true; break;
    case 6: t.rotate(90); break;
    case 7: t.rotate(270); mirror = true; break;
    case 8: t.rotate(270); break;
    default: break;
    }
    if (mirror)
        image = image.flipped(Qt::Horizontal);
    if (!t.isIdentity())
        image = image.transformed(t);
    return image;
}

QImage EmbeddedPreviews::atLeast(int minEdge)
{
    for (int i = 0; i < m_sizes.size(); ++i) {
        if (qMax(m_sizes[i].width(), m_sizes[i].height()) >= minEdge) {
            QImage image = load(i);
            if (!image.isNull())
                return image;
        }
    }
    return {};
}

QImage EmbeddedPreviews::largest()
{
    for (int i = int(m_sizes.size()) - 1; i >= 0; --i) {
        QImage image = load(i);
        if (!image.isNull())
            return image;
    }
    return {};
}

// --- audio cover art -----------------------------------------------------
//
// Each reader seeks to the tag and reads only it, capped so a corrupt length
// can't make us read (or allocate) a whole huge file.

namespace {

constexpr qint64 kMaxTag = 32LL * 1024 * 1024;

quint32 be32(const char *p) { return qFromBigEndian<quint32>(p); }
quint32 syncsafe(const char *p)
{
    const auto *u = reinterpret_cast<const uchar *>(p);
    return (quint32(u[0] & 0x7f) << 21) | (quint32(u[1] & 0x7f) << 14) | (quint32(u[2] & 0x7f) << 7)
           | quint32(u[3] & 0x7f);
}

QByteArray undoUnsync(const QByteArray &in)
{
    QByteArray out;
    out.reserve(in.size());
    for (qsizetype i = 0; i < in.size(); ++i) {
        out.append(in[i]);
        if (uchar(in[i]) == 0xff && i + 1 < in.size() && in[i + 1] == 0)
            ++i;
    }
    return out;
}

// Skips a NUL-terminated string in the given ID3 text encoding.
qsizetype skipString(const QByteArray &data, qsizetype pos, char encoding)
{
    const bool wide = encoding == 1 || encoding == 2;
    if (!wide) {
        const qsizetype end = data.indexOf('\0', pos);
        return end < 0 ? -1 : end + 1;
    }
    for (qsizetype i = pos; i + 1 < data.size(); i += 2)
        if (data[i] == 0 && data[i + 1] == 0)
            return i + 2;
    return -1;
}

QImage id3Cover(QFile &file)
{
    file.seek(0);
    const QByteArray header = file.read(10);
    if (header.size() < 10 || !header.startsWith("ID3"))
        return {};
    const int version = header[3];
    const bool unsync = header[5] & 0x80;
    const bool extended = header[5] & 0x40;
    const qint64 size = syncsafe(header.constData() + 6);
    if (size <= 0 || size > kMaxTag)
        return {};
    QByteArray tag = file.read(size);
    if (unsync && version < 4)
        tag = undoUnsync(tag);

    qsizetype pos = 0;
    if (extended && tag.size() >= 4) {
        const quint32 ext = version >= 4 ? syncsafe(tag.constData()) : be32(tag.constData()) + 4;
        pos = qsizetype(ext);
    }

    QByteArray best;
    int bestType = -1;
    const int idLen = version == 2 ? 3 : 4;
    const int headerLen = version == 2 ? 6 : 10;
    while (pos + headerLen <= tag.size()) {
        const QByteArray id = tag.mid(pos, idLen);
        if (id.isEmpty() || id[0] == 0)
            break; // padding
        quint32 frameSize;
        if (version == 2) {
            const auto *u = reinterpret_cast<const uchar *>(tag.constData() + pos + 3);
            frameSize = (quint32(u[0]) << 16) | (quint32(u[1]) << 8) | u[2];
        } else {
            frameSize = version >= 4 ? syncsafe(tag.constData() + pos + 4) : be32(tag.constData() + pos + 4);
        }
        const qsizetype bodyStart = pos + headerLen;
        if (frameSize == 0 || bodyStart + qsizetype(frameSize) > tag.size())
            break;
        QByteArray body = tag.mid(bodyStart, frameSize);
        // v2.4 marks unsynchronisation per frame.
        if (version >= 4 && (uchar(tag[pos + 9]) & 0x02))
            body = undoUnsync(body);

        if ((version == 2 && id == "PIC") || (version != 2 && id == "APIC")) {
            if (body.size() > 4) {
                const char encoding = body[0];
                qsizetype p = 1;
                if (version == 2)
                    p += 3; // image format, e.g. "JPG"
                else
                    p = skipString(body, p, 0); // MIME type (always Latin-1)
                if (p > 0 && p < body.size()) {
                    const int pictureType = uchar(body[p]);
                    p = skipString(body, p + 1, encoding); // description
                    if (p > 0 && p < body.size()) {
                        // Front cover (3) wins; otherwise the first picture.
                        if (bestType != 3 && (best.isEmpty() || pictureType == 3)) {
                            best = body.mid(p);
                            bestType = pictureType;
                        }
                    }
                }
            }
        }
        pos = bodyStart + frameSize;
    }
    return best.isEmpty() ? QImage() : QImage::fromData(best);
}

QImage flacCover(QFile &file)
{
    file.seek(0);
    if (file.read(4) != "fLaC")
        return {};
    QByteArray best;
    quint32 bestType = 0xffffffff;
    for (int blocks = 0; blocks < 128; ++blocks) {
        const QByteArray h = file.read(4);
        if (h.size() < 4)
            break;
        const bool last = uchar(h[0]) & 0x80;
        const int type = uchar(h[0]) & 0x7f;
        const quint32 length = (quint32(uchar(h[1])) << 16) | (quint32(uchar(h[2])) << 8) | uchar(h[3]);
        if (type == 6 && length <= kMaxTag) {
            const QByteArray b = file.read(length);
            if (b.size() < 32)
                break;
            qsizetype p = 0;
            auto u32 = [&](bool &ok) {
                if (p + 4 > b.size()) { ok = false; return quint32(0); }
                const quint32 v = be32(b.constData() + p);
                p += 4;
                return v;
            };
            bool ok = true;
            const quint32 pictureType = u32(ok);
            p += u32(ok);         // MIME
            p += u32(ok);         // description
            p += 16;              // width, height, depth, colours
            const quint32 dataLen = u32(ok);
            if (ok && p + qsizetype(dataLen) <= b.size() && (best.isEmpty() || pictureType == 3)
                && bestType != 3) {
                best = b.mid(p, dataLen);
                bestType = pictureType;
            }
        } else if (!file.seek(file.pos() + length)) {
            break;
        }
        if (last)
            break;
    }
    return best.isEmpty() ? QImage() : QImage::fromData(best);
}

// MP4/M4A: moov > udta > meta > ilst > covr > data. Atoms are skipped by
// seeking, so a large mdat (the audio) is never read.
QImage mp4Cover(QFile &file)
{
    struct Box { qint64 start, end; };
    auto findChild = [&](qint64 from, qint64 to, const char *want, Box *out) {
        qint64 pos = from;
        while (pos + 8 <= to) {
            if (!file.seek(pos))
                return false;
            const QByteArray h = file.read(8);
            if (h.size() < 8)
                return false;
            qint64 size = be32(h.constData());
            qint64 headerLen = 8;
            if (size == 1) {
                const QByteArray big = file.read(8);
                if (big.size() < 8)
                    return false;
                size = qint64(qFromBigEndian<quint64>(big.constData()));
                headerLen = 16;
            } else if (size == 0) {
                size = to - pos;
            }
            if (size < headerLen || pos + size > to)
                return false;
            if (h.mid(4, 4) == want) {
                *out = { pos + headerLen, pos + size };
                return true;
            }
            pos += size;
        }
        return false;
    };

    file.seek(0);
    const QByteArray ftyp = file.read(8);
    if (ftyp.size() < 8 || ftyp.mid(4, 4) != "ftyp")
        return {};
    Box moov, udta, meta, ilst, covr, data;
    if (!findChild(0, file.size(), "moov", &moov) || !findChild(moov.start, moov.end, "udta", &udta)
        || !findChild(udta.start, udta.end, "meta", &meta))
        return {};
    // meta is a "full box": 4 bytes of version and flags before its children.
    if (!findChild(meta.start + 4, meta.end, "ilst", &ilst) || !findChild(ilst.start, ilst.end, "covr", &covr)
        || !findChild(covr.start, covr.end, "data", &data))
        return {};
    const qint64 len = data.end - data.start - 8; // type + locale
    if (len <= 0 || len > kMaxTag || !file.seek(data.start + 8))
        return {};
    return QImage::fromData(file.read(len));
}

} // namespace

bool mayHaveCoverArt(const QString &mimeType)
{
    return mimeType == QLatin1String("audio/mpeg") || mimeType == QLatin1String("audio/flac")
        || mimeType == QLatin1String("audio/x-flac") || mimeType == QLatin1String("audio/mp4")
        || mimeType == QLatin1String("audio/x-m4a") || mimeType == QLatin1String("audio/m4a")
        || mimeType == QLatin1String("audio/aac") || mimeType == QLatin1String("audio/x-aiff");
}

QImage audioCoverArt(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    // By content, not extension: try each reader; each checks its magic.
    QImage image = id3Cover(file);
    if (image.isNull())
        image = flacCover(file);
    if (image.isNull())
        image = mp4Cover(file);
    return image;
}

} // namespace crow
