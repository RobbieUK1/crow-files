// crow-files: source 3, embedded previews and cover art, on generated files.

#include "EmbeddedPreview.h"
#include "Renderer.h"
#include "ThumbnailProvider.h"

#include <QBuffer>
#include <QColor>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QProcess>
#include <QRandomGenerator>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QtEndian>

#include <exiv2/exiv2.hpp>

using namespace crow;

namespace {

QByteArray encoded(const QImage &image, const char *format)
{
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, format);
    return bytes;
}

QImage solid(int w, int h, QColor c)
{
    QImage image(w, h, QImage::Format_RGB32);
    image.fill(c);
    return image;
}

void writeBytes(const QString &path, const QByteArray &bytes)
{
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(bytes);
}

// A JPEG of `main` with `thumb` embedded as its EXIF thumbnail.
void writeJpegWithThumb(const QString &path, const QImage &main, const QImage &thumb, int orientation = 1)
{
    QVERIFY(main.save(path, "JPEG", 85));
    auto image = Exiv2::ImageFactory::open(QFile::encodeName(path).toStdString());
    image->readMetadata();
    Exiv2::ExifData &exif = image->exifData();
    const QByteArray t = encoded(thumb, "JPEG");
    Exiv2::ExifThumb(exif).setJpegThumbnail(reinterpret_cast<const Exiv2::byte *>(t.constData()), size_t(t.size()));
    if (orientation != 1)
        exif["Exif.Image.Orientation"] = uint16_t(orientation);
    image->writeMetadata();
}

QImage noise(int w, int h)
{
    QImage image(w, h, QImage::Format_RGB32);
    auto *rng = QRandomGenerator::global();
    for (int y = 0; y < h; ++y) {
        auto *line = reinterpret_cast<QRgb *>(image.scanLine(y));
        for (int x = 0; x < w; ++x)
            line[x] = rng->generate();
    }
    return image;
}

// A TIFF-based file shaped like a RAW: IFD0 is a reduced-size image whose
// data is an embedded JPEG preview, the layout most RAW formats use.
QByteArray fakeRaw(const QImage &preview)
{
    const QByteArray jpg = encoded(preview, "JPEG");
    const QByteArray make("Crow\0", 5);
    const quint32 ifdOffset = 8;
    const quint16 n = 7;
    const quint32 dataOffset = ifdOffset + 2 + n * 12 + 4;
    const quint32 makeOffset = dataOffset;
    const quint32 jpgOffset = makeOffset + quint32(make.size());

    QByteArray out("II*\0", 4);
    auto u16 = [&](quint16 v) { char b[2]; qToLittleEndian(v, b); out.append(b, 2); };
    auto u32 = [&](quint32 v) { char b[4]; qToLittleEndian(v, b); out.append(b, 4); };
    auto entry = [&](quint16 tag, quint16 type, quint32 count, quint32 value) {
        u16(tag); u16(type); u32(count);
        if (type == 3) { u16(quint16(value)); u16(0); } else { u32(value); }
    };
    u32(ifdOffset);
    u16(n);
    entry(0x00FE, 4, 1, 1);                          // NewSubfileType: reduced
    entry(0x0100, 4, 1, quint32(preview.width()));
    entry(0x0101, 4, 1, quint32(preview.height()));
    entry(0x0103, 3, 1, 6);                          // old-style JPEG
    entry(0x010F, 2, quint32(make.size()), makeOffset);
    entry(0x0201, 4, 1, jpgOffset);                  // JPEGInterchangeFormat
    entry(0x0202, 4, 1, quint32(jpg.size()));
    u32(0);
    out.append(make);
    out.append(jpg);
    return out;
}

QByteArray be32(quint32 v) { char b[4]; qToBigEndian(v, b); return QByteArray(b, 4); }
QByteArray syncsafe(quint32 v)
{
    QByteArray b(4, 0);
    b[0] = char((v >> 21) & 0x7f); b[1] = char((v >> 14) & 0x7f); b[2] = char((v >> 7) & 0x7f); b[3] = char(v & 0x7f);
    return b;
}

QByteArray mp3(int version, const QByteArray &picture, bool frontCoverSecond = false)
{
    QByteArray frames;
    // A text frame first, so the reader has to walk past it.
    const QByteArray title = QByteArray("\0Song", 5);
    auto frame = [&](const QByteArray &id, const QByteArray &body) {
        if (version == 2) {
            const quint32 s = quint32(body.size());
            frames += id;
            frames += char(s >> 16); frames += char(s >> 8); frames += char(s);
        } else {
            frames += id;
            frames += version == 4 ? syncsafe(quint32(body.size())) : be32(quint32(body.size()));
            frames += QByteArray(2, 0);
        }
        frames += body;
    };
    frame(version == 2 ? "TT2" : "TIT2", title);
    auto pic = [&](int type, const QByteArray &data) {
        QByteArray body;
        body += char(0); // Latin-1
        if (version == 2) body += "PNG"; else body += QByteArray("image/png\0", 10);
        body += char(type);
        body += QByteArray("desc\0", 5);
        body += data;
        frame(version == 2 ? "PIC" : "APIC", body);
    };
    if (frontCoverSecond) {
        pic(4, encoded(solid(40, 40, Qt::red), "PNG")); // back cover
        pic(3, picture);
    } else {
        pic(3, picture);
    }
    frames += QByteArray(64, 0); // padding

    QByteArray out("ID3");
    out += char(version); out += char(0); out += char(0);
    out += syncsafe(quint32(frames.size()));
    out += frames;
    out += QByteArray(4096, char(0xff)); // "audio"
    return out;
}

QByteArray flac(const QByteArray &picture)
{
    QByteArray out("fLaC");
    QByteArray streaminfo(34, 0);
    out += char(0); out += char(0); out += char(0); out += char(34);
    out += streaminfo;
    QByteArray block;
    block += be32(3);
    block += be32(9) + "image/png";
    block += be32(0);
    block += be32(64) + be32(64) + be32(24) + be32(0);
    block += be32(quint32(picture.size())) + picture;
    out += char(0x80 | 6);
    const quint32 s = quint32(block.size());
    out += char(s >> 16); out += char(s >> 8); out += char(s);
    out += block;
    out += QByteArray(4096, char(0x55));
    return out;
}

QByteArray box(const char *type, const QByteArray &payload)
{
    return be32(quint32(payload.size() + 8)) + QByteArray(type, 4) + payload;
}

QByteArray m4a(const QByteArray &picture)
{
    const QByteArray data = box("data", be32(14) + be32(0) + picture);
    const QByteArray ilst = box("ilst", box("covr", data));
    const QByteArray meta = box("meta", QByteArray(4, 0) + box("hdlr", QByteArray(25, 0)) + ilst);
    const QByteArray moov = box("moov", box("mvhd", QByteArray(100, 0)) + box("udta", meta));
    // The audio comes first, as in many files: it must be skipped, not read.
    return box("ftyp", QByteArray("M4A \0\0\0\0", 8)) + box("mdat", QByteArray(200000, char(0x11))) + moov;
}

bool isMostly(const QImage &image, QColor color)
{
    const QColor c(image.pixel(image.width() / 2, image.height() / 2));
    return qAbs(c.red() - color.red()) < 40 && qAbs(c.green() - color.green()) < 40
        && qAbs(c.blue() - color.blue()) < 40;
}

} // namespace

class TestEmbeddedPreview : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_dir;
    QString path(const QString &name) const { return m_dir.filePath(name); }

private Q_SLOTS:
    void initTestCase()
    {
        QVERIFY(m_dir.isValid());
        qputenv("XDG_CACHE_HOME", m_dir.filePath(QStringLiteral("cache")).toUtf8());
        initEmbeddedPreviews();
        writeJpegWithThumb(path(QStringLiteral("photo.jpg")), solid(2000, 1500, Qt::red), solid(320, 240, Qt::green));
        writeJpegWithThumb(path(QStringLiteral("small-thumb.jpg")), solid(2000, 1500, Qt::red),
                           solid(160, 120, Qt::green));
        writeJpegWithThumb(path(QStringLiteral("rotated.jpg")), solid(2000, 1500, Qt::red),
                           solid(320, 240, Qt::green), 6);
        QVERIFY(solid(800, 600, Qt::blue).save(path(QStringLiteral("plain.jpg")), "JPEG"));
        writeBytes(path(QStringLiteral("camera.dng")), fakeRaw(solid(1600, 1200, Qt::cyan)));
        writeBytes(path(QStringLiteral("garbage.jpg")), QByteArray("\xff\xd8\xff\xe1\xff\xff junk"));
        writeBytes(path(QStringLiteral("truncated.dng")), fakeRaw(solid(1600, 1200, Qt::cyan)).left(60));
    }

    void findsExifThumbnail()
    {
        EmbeddedPreviews p(path(QStringLiteral("photo.jpg")));
        QCOMPARE(p.sizes(), QList<QSize>({ QSize(320, 240) }));
        const QImage image = p.atLeast(256);
        QCOMPARE(image.size(), QSize(320, 240));
        QVERIFY(isMostly(image, Qt::green)); // the preview, not the red picture
        QVERIFY(p.atLeast(512).isNull());
    }

    void rotatesUpright()
    {
        EmbeddedPreviews p(path(QStringLiteral("rotated.jpg")));
        QCOMPARE(p.largest().size(), QSize(240, 320));
    }

    void findsRawPreview()
    {
        EmbeddedPreviews p(path(QStringLiteral("camera.dng")));
        QVERIFY(!p.isEmpty());
        const QImage image = p.atLeast(1024);
        QCOMPARE(image.size(), QSize(1600, 1200));
        QVERIFY(isMostly(image, Qt::cyan));
    }

    void nothingInsideOrBroken()
    {
        QVERIFY(EmbeddedPreviews(path(QStringLiteral("plain.jpg"))).isEmpty());
        QVERIFY(EmbeddedPreviews(path(QStringLiteral("garbage.jpg"))).isEmpty());
        QVERIFY(EmbeddedPreviews(path(QStringLiteral("truncated.dng"))).isEmpty());
        QVERIFY(EmbeddedPreviews(path(QStringLiteral("missing.jpg"))).isEmpty());
        QVERIFY(!EmbeddedPreviews::mayHavePreviews(QStringLiteral("image/png")));
        QVERIFY(EmbeddedPreviews::mayHavePreviews(QStringLiteral("image/x-canon-cr2")));
        QVERIFY(!EmbeddedPreviews::mayHavePreviews(QStringLiteral("video/mp4")));
    }

    void coverArt_data()
    {
        QTest::addColumn<QByteArray>("file");
        const QByteArray png = encoded(solid(64, 64, Qt::magenta), "PNG");
        const QByteArray jpg = encoded(solid(64, 64, Qt::magenta), "JPEG");
        QTest::newRow("id3v2.3") << mp3(3, png);
        QTest::newRow("id3v2.4") << mp3(4, jpg);
        QTest::newRow("id3v2.2") << mp3(2, png);
        QTest::newRow("front cover preferred") << mp3(3, png, true);
        QTest::newRow("flac") << flac(png);
        QTest::newRow("m4a") << m4a(jpg);
    }

    void coverArt()
    {
        QFETCH(QByteArray, file);
        const QString p = path(QStringLiteral("song.bin"));
        writeBytes(p, file);
        const QImage cover = audioCoverArt(p);
        QCOMPARE(cover.size(), QSize(64, 64));
        QVERIFY(isMostly(cover, Qt::magenta));

        // Cut short anywhere: no crash, no picture.
        for (int cut : { 5, 12, 40, int(file.size() / 3) }) {
            writeBytes(p, file.left(cut));
            Q_UNUSED(audioCoverArt(p));
        }
    }

    void noCoverArt()
    {
        writeBytes(path(QStringLiteral("plain.mp3")), QByteArray(8192, char(0xff)));
        QVERIFY(audioCoverArt(path(QStringLiteral("plain.mp3"))).isNull());
    }

    void rendererUsesPreviewFirst()
    {
        const QString p = path(QStringLiteral("photo.jpg"));
        RenderResult r = render({ p, LocationKind::Drive, { 128, 256 }, 0 });
        QCOMPARE(outcomeName(r.outcome), QStringLiteral("made"));
        QCOMPARE(r.source, QStringLiteral("embedded"));
        QCOMPARE(r.buckets, QList<int>({ 128, 256 }));
        QVERIFY(isMostly(ThumbnailCache::loadValid(p, 256), Qt::green));

        // 512 is bigger than the preview: that one needs the real picture.
        r = render({ p, LocationKind::Local, { 512 }, 0 });
        QCOMPARE(r.source, QStringLiteral("decode"));
        QVERIFY(isMostly(ThumbnailCache::loadValid(p, 512), Qt::red));
    }

    void smallPreviewBeatsNothing()
    {
        // Over the decode limit, and the preview is smaller than asked for.
        const QString p = path(QStringLiteral("small-thumb.jpg"));
        const RenderResult r = render({ p, LocationKind::Nas, { 128, 256 }, 1 });
        QCOMPARE(outcomeName(r.outcome), QStringLiteral("made"));
        QCOMPARE(r.source, QStringLiteral("embedded + embedded (small)"));
        QCOMPARE(ThumbnailCache::loadValid(p, 256).size(), QSize(160, 120));
        QVERIFY(!ThumbnailCache::hasFailed(p));
    }

    void rawWithoutDecoder()
    {
        const RenderResult r = render({ path(QStringLiteral("camera.dng")), LocationKind::Local, { 128, 256 }, 0 });
        QCOMPARE(outcomeName(r.outcome), QStringLiteral("made"));
        QCOMPARE(r.source, QStringLiteral("embedded"));
    }

    void audioThroughRenderer()
    {
        const QString song = path(QStringLiteral("cover.mp3"));
        writeBytes(song, mp3(3, encoded(solid(300, 300, Qt::magenta), "PNG")));
        RenderResult r = render({ song, LocationKind::Local, { 128, 256 }, 0 });
        QCOMPARE(outcomeName(r.outcome), QStringLiteral("made"));
        QCOMPARE(r.source, QStringLiteral("cover art"));
        QVERIFY(looksThumbnailable(QStringLiteral("x.mp3")));
        QVERIFY(looksThumbnailable(QStringLiteral("x.flac")));
        QVERIFY(looksThumbnailable(QStringLiteral("x.m4a")));

        r = render({ path(QStringLiteral("plain.mp3")), LocationKind::Local, { 128 }, 0 });
        // Skipped, not failed: nothing is wrong with an MP3 without a cover.
        QCOMPARE(outcomeName(r.outcome), QStringLiteral("skipped"));
        QCOMPARE(r.detail, QStringLiteral("no cover art"));
        QVERIFY(!ThumbnailCache::hasFailed(path(QStringLiteral("plain.mp3"))));
    }

    void readsOnlyPartOfTheFileOnSlowStorage()
    {
#ifndef CROW_SLOWFS_BIN
        QSKIP("built without FUSE");
#else
        if (!QFile::exists(QStringLiteral("/dev/fuse"))
            || QStandardPaths::findExecutable(QStringLiteral("fusermount3")).isEmpty())
            QSKIP("FUSE is not available here");
        const QString backing = path(QStringLiteral("slow-backing"));
        const QString mnt = path(QStringLiteral("slow-mnt"));
        const QString log = path(QStringLiteral("reads.log"));
        QDir().mkpath(backing);
        QDir().mkpath(mnt);
        // Noise doesn't compress: a big file, like a real photo.
        writeJpegWithThumb(backing + QStringLiteral("/big.jpg"), noise(2500, 2000), solid(320, 240, Qt::green));
        const qint64 size = QFileInfo(backing + QStringLiteral("/big.jpg")).size();
        QVERIFY(size > 3 * 1024 * 1024);

        QProcess fs;
        fs.start(QStringLiteral(CROW_SLOWFS_BIN),
                 { backing, mnt, QStringLiteral("-f"), QStringLiteral("--latency=0"), QStringLiteral("--read-log=") + log });
        QVERIFY(fs.waitForStarted());
        QVERIFY(QTest::qWaitFor([&] { return QFileInfo::exists(mnt + QStringLiteral("/big.jpg")); }, 5000));

        const RenderResult r = render({ mnt + QStringLiteral("/big.jpg"), LocationKind::Nas, { 128, 256 }, 0 });
        QProcess::execute(QStringLiteral("fusermount3"), { QStringLiteral("-u"), mnt });
        fs.waitForFinished(5000);

        QCOMPARE(r.source, QStringLiteral("embedded"));
        QFile f(log);
        QVERIFY(f.open(QIODevice::ReadOnly));
        qint64 total = 0;
        int opens = 0;
        for (const QByteArray &line : f.readAll().split('\n')) {
            if (line.isEmpty())
                continue;
            total += line.split('\t').value(0).toLongLong();
            ++opens;
        }
        // A tenth of the bytes, and a single open: on slow storage each
        // open is a round trip.
        QVERIFY2(total > 0 && total < size / 10,
                 qPrintable(QStringLiteral("read %1 of %2 bytes").arg(total).arg(size)));
        QVERIFY2(opens == 1, qPrintable(QStringLiteral("opened %1 times").arg(opens)));
#endif
    }
};

QTEST_GUILESS_MAIN(TestEmbeddedPreview)
#include "tst_embeddedpreview.moc"
