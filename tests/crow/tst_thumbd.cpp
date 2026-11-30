// crow-files: crow-thumbd end to end, on generated pictures in a temp
// directory, with XDG_CACHE_HOME/CONFIG/DATA pointed there too. Nothing
// real is read or written.

#include "CacheRepair.h"
#include "LocationDetector.h"
#include "Service.h"
#include "ThumbnailProvider.h"

#include <QColor>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QScopeGuard>
#include <QProcess>
#include <QRandomGenerator>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QUrl>

#include <csignal>
#include <gio/gio.h>
#include <memory>

using namespace crow;

namespace {

// What GNOME Files asks: does GLib accept this file's cached thumbnail?
bool gioThumbnailValid(const QString &path, const char *size = "normal")
{
    GFile *file = g_file_new_for_path(QFile::encodeName(path).constData());
    const QByteArray attr = QByteArray("thumbnail::is-valid-") + size;
    GFileInfo *info = g_file_query_info(file, attr.constData(), G_FILE_QUERY_INFO_NONE, nullptr, nullptr);
    const bool valid = info && g_file_info_get_attribute_boolean(info, attr.constData());
    if (info)
        g_object_unref(info);
    g_object_unref(file);
    return valid;
}

// A thumbnail as Qt saves it by default: long text compressed into zTXt.
void writeOldStyleThumbnail(const QString &source, const QString &software)
{
    const QString cached = ThumbnailCache::cachePathFor(source, 128);
    QDir().mkpath(QFileInfo(cached).absolutePath());
    const QFileInfo info(source);
    QImage image(64, 48, QImage::Format_ARGB32);
    image.fill(Qt::darkCyan);
    image.setText(QStringLiteral("Thumb::URI"), QString::fromLatin1(QUrl::fromLocalFile(source).toEncoded()));
    image.setText(QStringLiteral("Thumb::MTime"), QString::number(info.lastModified().toSecsSinceEpoch()));
    image.setText(QStringLiteral("Thumb::Size"), QString::number(info.size()));
    image.setText(QStringLiteral("Software"), software);
    QVERIFY(image.save(cached, "png"));
}

void writeImage(const QString &path, int w, int h, QColor color, const char *format = nullptr)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QImage image(w, h, QImage::Format_RGB32);
    image.fill(color);
    QVERIFY(image.save(path, format));
}

void writeNoise(const QString &path, int w, int h)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QImage image(w, h, QImage::Format_RGB32);
    auto *rng = QRandomGenerator::global();
    for (int y = 0; y < h; ++y) {
        auto *line = reinterpret_cast<QRgb *>(image.scanLine(y));
        for (int x = 0; x < w; ++x)
            line[x] = rng->generate();
    }
    QVERIFY(image.save(path, "PNG"));
}

void writeFile(const QString &path, const QByteArray &bytes)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(bytes);
}

bool cached(const QString &path, int bucket)
{
    return !ThumbnailCache::loadValid(path, bucket).isNull();
}

} // namespace

class TestThumbd : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_root;
    QString m_photos, m_many, m_other;
    std::unique_ptr<Service> m_service;

    QString configPath() const { return m_root.filePath(QStringLiteral("config/crow-files/locations.toml")); }
    QString indexPath() const { return m_root.filePath(QStringLiteral("data/crow-files/index.sqlite")); }

    void writeConfig(const QByteArray &text) { writeFile(configPath(), text); }

    Service *startService(const QByteArray &config, const LocationDetector *detector = nullptr)
    {
        writeConfig(config);
        Service::Options o;
        o.configPath = configPath();
        o.indexPath = indexPath();
        o.flushIntervalMs = 50;
        o.pollCheckMs = 100;
        o.dirChangeDebounceMs = 100;
        o.detectorRefreshMs = 600000;
        o.probeTimeoutMs = 500;
        o.recheckMs = 300;
        o.stuckMs = 1500;
        o.watchdogMs = 200;
        o.healthCheckMs = 300;
        m_service = std::make_unique<Service>(o);
        if (detector)
            m_service->setDetector(*detector);
        m_service->start();
        return m_service.get();
    }

    bool waitIdle(int ms = 20000)
    {
        QTest::qWait(50);
        return QTest::qWaitFor([&] { return m_service->idle(); }, ms);
    }

    QJsonObject session() const { return m_service->status().value(QStringLiteral("session")).toObject(); }

    QByteArray watchConfig(const QString &path, const QByteArray &extra = {}) const
    {
        return "[[watch]]\npath = \"" + path.toUtf8() + "\"\nprecache = true\n" + extra;
    }

private Q_SLOTS:
    void initTestCase()
    {
        QVERIFY(m_root.isValid());
        qputenv("XDG_CACHE_HOME", m_root.filePath(QStringLiteral("cache")).toUtf8());
        qputenv("XDG_CONFIG_HOME", m_root.filePath(QStringLiteral("config")).toUtf8());
        qputenv("XDG_DATA_HOME", m_root.filePath(QStringLiteral("data")).toUtf8());
        QVERIFY(QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation).startsWith(m_root.path()));

        m_photos = m_root.filePath(QStringLiteral("photos"));
        for (int i = 1; i <= 10; ++i)
            writeImage(QStringLiteral("%1/photo-%2.jpg").arg(m_photos).arg(i, 2, 10, QLatin1Char('0')),
                       800, 600, QColor::fromHsv(i * 30, 200, 200));
        writeImage(m_photos + QStringLiteral("/diagram.png"), 300, 300, Qt::blue);
        writeFile(m_photos + QStringLiteral("/broken.jpg"), QByteArray("\xff\xd8\xff this is not a jpeg"));
        writeImage(m_photos + QStringLiteral("/.hidden.jpg"), 100, 100, Qt::red);
        writeFile(m_photos + QStringLiteral("/notes.txt"), "hello");
        for (int i = 1; i <= 3; ++i)
            writeImage(QStringLiteral("%1/sub/inner-%2.jpg").arg(m_photos).arg(i), 400, 300, Qt::green);

        m_many = m_root.filePath(QStringLiteral("many"));
        for (int i = 0; i < 150; ++i)
            writeImage(QStringLiteral("%1/img-%2.png").arg(m_many).arg(i, 3, 10, QLatin1Char('0')), 64, 64,
                       QColor::fromHsv(i % 360, 150, 150));

        m_other = m_root.filePath(QStringLiteral("other"));
        for (int i = 0; i < 5; ++i)
            writeImage(QStringLiteral("%1/o-%2.jpg").arg(m_other).arg(i), 600, 400, Qt::yellow);
    }

    void storedThumbnailsAreValidForGnome()
    {
        // A path long enough that Qt would have compressed its URI.
        const QString source = m_root.filePath(QStringLiteral("gnome/A folder with a fairly long name/photo.png"));
        writeImage(source, 300, 200, Qt::magenta);
        QImage thumb(128, 85, QImage::Format_ARGB32);
        thumb.fill(Qt::magenta);
        ThumbnailCache::store(source, 128, thumb);
        QVERIFY(gioThumbnailValid(source));
        const QImage back = ThumbnailCache::loadValid(source, 128);
        QCOMPARE(back.size(), thumb.size());
        QCOMPARE(back.text(QStringLiteral("Software")), QStringLiteral("omanta"));
    }

    void cacheRepairFixesOldThumbnails()
    {
        const QString ours = m_root.filePath(QStringLiteral("gnome/old/one made by omanta before the fix.png"));
        const QString theirs = m_root.filePath(QStringLiteral("gnome/old/one made by some other program.png"));
        writeImage(ours, 300, 200, Qt::cyan);
        writeImage(theirs, 300, 200, Qt::cyan);
        writeOldStyleThumbnail(ours, QStringLiteral("omanta"));
        writeOldStyleThumbnail(theirs, QStringLiteral("someone-else"));
        QVERIFY(!gioThumbnailValid(ours));

        const QString root = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation)
                             + QStringLiteral("/thumbnails");
        const QByteArray otherBefore = [&] {
            QFile f(ThumbnailCache::cachePathFor(theirs, 128));
            return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
        }();
        CacheRepairResult r = repairPngText(root);
        QCOMPARE(r.repaired, 1);
        QCOMPARE(r.failed, 0);
        QVERIFY(gioThumbnailValid(ours));
        QVERIFY(!ThumbnailCache::loadValid(ours, 128).isNull());
        QFile other(ThumbnailCache::cachePathFor(theirs, 128));
        QVERIFY(other.open(QIODevice::ReadOnly));
        QCOMPARE(other.readAll(), otherBefore); // someone else's file is left alone

        r = repairPngText(root);
        QCOMPARE(r.repaired, 0);
    }

    void cleanup()
    {
        m_service.reset();
        // Each test starts from an empty cache and index.
        QDir(m_root.filePath(QStringLiteral("cache"))).removeRecursively();
        QDir(m_root.filePath(QStringLiteral("data"))).removeRecursively();
    }

    void writesTemplateOnFirstRun()
    {
        QFile::remove(configPath());
        Service::Options o;
        o.configPath = configPath();
        o.indexPath = indexPath();
        m_service = std::make_unique<Service>(o);
        m_service->start();
        QVERIFY(QFile::exists(configPath()));
        QVERIFY(m_service->configError().isEmpty());
        QVERIFY(m_service->config().watches.isEmpty());
        QVERIFY(waitIdle());
    }

    void precachesWatchedFolder()
    {
        startService(watchConfig(m_photos));
        QVERIFY(waitIdle());

        for (int i = 1; i <= 10; ++i) {
            const QString p = QStringLiteral("%1/photo-%2.jpg").arg(m_photos).arg(i, 2, 10, QLatin1Char('0'));
            QVERIFY2(cached(p, 128) && cached(p, 256), qPrintable(p));
        }
        QVERIFY(cached(m_photos + QStringLiteral("/diagram.png"), 256));
        QVERIFY(cached(m_photos + QStringLiteral("/sub/inner-2.jpg"), 128));
        QVERIFY(!cached(m_photos + QStringLiteral("/.hidden.jpg"), 128));
        QVERIFY(ThumbnailCache::hasFailed(m_photos + QStringLiteral("/broken.jpg")));

        const QJsonObject s = m_service->status();
        QCOMPARE(s.value(QStringLiteral("state")).toString(), QStringLiteral("idle"));
        QCOMPARE(session().value(QStringLiteral("made")).toInt(), 14);
        QCOMPARE(session().value(QStringLiteral("failed")).toInt(), 1);
        QCOMPARE(session().value(QStringLiteral("made_from")).toObject().value(QStringLiteral("decode")).toInt(), 14);
        const QJsonObject w = s.value(QStringLiteral("watches")).toArray().at(0).toObject();
        QCOMPARE(w.value(QStringLiteral("files")).toInt(), 15);
        QCOMPARE(w.value(QStringLiteral("kind")).toString(), QStringLiteral("local"));
        QVERIFY(w.value(QStringLiteral("last_scan")).toInteger() > 0);

        // A restart trusts the index: nothing is even queued again.
        m_service.reset();
        startService(watchConfig(m_photos));
        QVERIFY(waitIdle());
        QCOMPARE(session().value(QStringLiteral("made")).toInt(), 0);
        QCOMPARE(session().value(QStringLiteral("already_cached")).toInt(), 0);
        QCOMPARE(session().value(QStringLiteral("failed")).toInt(), 0);

        // "Scan now" checks the cache itself, so a cleared cache is refilled.
        QDir(m_root.filePath(QStringLiteral("cache/thumbnails/normal"))).removeRecursively();
        m_service->scanNow();
        QVERIFY(waitIdle());
        QVERIFY(cached(m_photos + QStringLiteral("/photo-03.jpg"), 128));
        QCOMPARE(session().value(QStringLiteral("made")).toInt(), 14);
    }

    void localNeedsPrecacheToCrawl()
    {
        startService("[[watch]]\npath = \"" + m_photos.toUtf8() + "\"\n");
        QVERIFY(waitIdle());
        QCOMPARE(session().value(QStringLiteral("made")).toInt(), 0);
        const QJsonObject w = m_service->status().value(QStringLiteral("watches")).toArray().at(0).toObject();
        QCOMPARE(w.value(QStringLiteral("precache")).toBool(), false);
    }

    void seesChangesInWatchedLocalFolders()
    {
        const QString live = m_root.filePath(QStringLiteral("live"));
        writeImage(live + QStringLiteral("/a.jpg"), 300, 200, Qt::red);
        startService(watchConfig(live));
        QVERIFY(waitIdle());
        QVERIFY(cached(live + QStringLiteral("/a.jpg"), 128));

        QSignalSpy ready(m_service.get(), &Service::thumbnailReady);
        // Edited file (new mtime), new file, and a new subfolder.
        QThread::msleep(1100); // Thumb::MTime has one-second resolution
        writeImage(live + QStringLiteral("/a.jpg"), 300, 200, Qt::blue);
        writeImage(live + QStringLiteral("/b.jpg"), 300, 200, Qt::green);
        writeImage(live + QStringLiteral("/newsub/c.jpg"), 300, 200, Qt::cyan);

        auto readyFor = [&](const QString &p) {
            for (const auto &args : std::as_const(ready))
                if (args.at(0).toString() == p)
                    return true;
            return false;
        };
        QTRY_VERIFY_WITH_TIMEOUT(readyFor(live + QStringLiteral("/a.jpg")), 10000);
        QTRY_VERIFY_WITH_TIMEOUT(readyFor(live + QStringLiteral("/b.jpg")), 10000);
        QTRY_VERIFY_WITH_TIMEOUT(readyFor(live + QStringLiteral("/newsub/c.jpg")), 10000);
        const QImage now = ThumbnailCache::loadValid(live + QStringLiteral("/a.jpg"), 128);
        QVERIFY(!now.isNull());
        QCOMPARE(QColor(now.pixel(5, 5)).blue() > 200, true); // the new, blue picture
    }

    void visibleFilesJumpTheQueue()
    {
        // One worker, so order is observable.
        startService(watchConfig(m_many, "\n[policy.local]\nparallel_jobs = 1\n"));
        QSignalSpy ready(m_service.get(), &Service::thumbnailReady);
        const QString urgent = m_many + QStringLiteral("/img-149.png");
        QTest::qWait(20); // let the crawl queue the folder first
        m_service->prioritise(QStringLiteral("window-1"), { urgent }, QString(), 128);
        QTRY_VERIFY_WITH_TIMEOUT(
            std::any_of(ready.cbegin(), ready.cend(), [&](const QList<QVariant> &a) { return a.at(0).toString() == urgent; }),
            20000);
        qsizetype position = -1;
        for (qsizetype i = 0; i < ready.size(); ++i)
            if (ready.at(i).at(0).toString() == urgent && position < 0)
                position = i;
        QVERIFY2(position < 15, qPrintable(QStringLiteral("came out at position %1").arg(position)));
        QVERIFY(waitIdle(60000));
    }

    void openFolderWithoutWatch()
    {
        startService(QByteArray());
        m_service->prioritise(QStringLiteral("window-1"), {}, m_other, 256);
        QVERIFY(waitIdle());
        for (int i = 0; i < 5; ++i)
            QVERIFY(cached(QStringLiteral("%1/o-%2.jpg").arg(m_other).arg(i), 256));
        QVERIFY(!cached(m_other + QStringLiteral("/o-0.jpg"), 128)); // only the size asked for
    }

    void closedWindowsWorkIsDropped()
    {
        startService("[policy.local]\nparallel_jobs = 1\n");
        m_service->prioritise(QStringLiteral("window-1"), {}, m_many, 128);
        QTRY_VERIFY_WITH_TIMEOUT(m_service->status().value(QStringLiteral("queued")).toInt() > 50, 5000);
        m_service->forgetClient(QStringLiteral("window-1"));
        QCOMPARE(m_service->status().value(QStringLiteral("queued")).toInt(), 0);
        QVERIFY(waitIdle());
        QVERIFY(session().value(QStringLiteral("made")).toInt() < 100);
    }

    void pauseStopsBackgroundOnly()
    {
        startService("paused = true\n" + watchConfig(m_photos));
        QVERIFY(waitIdle());
        QCOMPARE(m_service->status().value(QStringLiteral("state")).toString(), QStringLiteral("paused"));
        QCOMPARE(session().value(QStringLiteral("made")).toInt(), 0);

        const QString shown = m_photos + QStringLiteral("/photo-05.jpg");
        m_service->prioritise(QStringLiteral("window-1"), { shown }, QString(), 128);
        QVERIFY(waitIdle());
        QVERIFY(cached(shown, 128));
        QCOMPARE(session().value(QStringLiteral("made")).toInt(), 1);

        // Un-pausing in the file picks the crawl back up.
        writeConfig(watchConfig(m_photos));
        QTRY_VERIFY_WITH_TIMEOUT(session().value(QStringLiteral("made")).toInt() >= 14, 20000);
    }

    void userPauseAndResume()
    {
        startService(watchConfig(m_many, "\n[policy.local]\nparallel_jobs = 1\n"));
        m_service->setPaused(true);
        QVERIFY(waitIdle());
        const int madeWhilePaused = session().value(QStringLiteral("made")).toInt();
        QVERIFY(madeWhilePaused < 150);
        m_service->setPaused(false);
        QVERIFY(waitIdle(60000));
        QCOMPARE(session().value(QStringLiteral("made")).toInt(), 150);
    }

    void badConfigKeepsLastGood()
    {
        startService(watchConfig(m_other));
        QVERIFY(waitIdle());
        QSignalSpy loaded(m_service.get(), &Service::configLoaded);
        writeConfig("[[watch]]\npath = \"" + m_other.toUtf8() + "\"\nprecache = maybe\n");
        QTRY_VERIFY_WITH_TIMEOUT(!m_service->configError().isEmpty(), 5000);
        QVERIFY2(m_service->configError().startsWith(QStringLiteral("line 3")), qPrintable(m_service->configError()));
        QCOMPARE(m_service->config().watches.size(), 1);
        QVERIFY(m_service->status().contains(QStringLiteral("config_error")));

        writeConfig(QByteArray());
        QTRY_VERIFY_WITH_TIMEOUT(m_service->configError().isEmpty(), 5000);
        QCOMPARE(m_service->config().watches.size(), 0);
    }

    void networkSizeLimit()
    {
        const QString nas = m_root.filePath(QStringLiteral("nas"));
        writeNoise(nas + QStringLiteral("/huge.png"), 1200, 1200); // a few MB
        writeImage(nas + QStringLiteral("/small.jpg"), 300, 200, Qt::gray);
        QVERIFY(QFileInfo(nas + QStringLiteral("/huge.png")).size() > 1024 * 1024);

        // Pretend that folder is a NAS share.
        const LocationDetector detector = LocationDetector::fromText(
            "1 0 0:1 / / rw - ext4 /dev/root rw\n"
            "2 1 0:2 / " + nas.toUtf8() + " rw - cifs //ugreen.local/photos rw\n", QByteArray());
        startService("[[watch]]\npath = \"" + nas.toUtf8() + "\"\n[policy.nas]\nmax_decode_mb = 1\n", &detector);
        QVERIFY(waitIdle());
        const QJsonObject w = m_service->status().value(QStringLiteral("watches")).toArray().at(0).toObject();
        QCOMPARE(w.value(QStringLiteral("kind")).toString(), QStringLiteral("nas"));
        QVERIFY(cached(nas + QStringLiteral("/small.jpg"), 128));
        QVERIFY(!cached(nas + QStringLiteral("/huge.png"), 128));
        QCOMPARE(session().value(QStringLiteral("skipped")).toInt(), 1);

        // Raising the limit gives it another go.
        writeConfig("[[watch]]\npath = \"" + nas.toUtf8() + "\"\n[policy.nas]\nmax_decode_mb = 100\n");
        QTRY_VERIFY_WITH_TIMEOUT(m_service->config().policy(LocationKind::Nas).maxDecodeBytes == 100LL << 20, 5000);
        m_service->scanNow();
        QVERIFY(waitIdle());
        QVERIFY(cached(nas + QStringLiteral("/huge.png"), 128));
    }

private:
#ifdef CROW_SLOWFS_BIN
    // A fake NAS over the 150-picture folder; always unfrozen and unmounted.
    struct FakeNas
    {
        QProcess fs;
        QString mnt;
        bool frozen = false;
        bool ok = false;
        FakeNas(const QString &backing, const QString &mountPoint)
            : mnt(mountPoint)
        {
            QDir().mkpath(mnt);
            fs.start(QStringLiteral(CROW_SLOWFS_BIN), { backing, mnt, QStringLiteral("-f"), QStringLiteral("--latency=5"),
                                                        QStringLiteral("-oattr_timeout=0,entry_timeout=0") });
            ok = fs.waitForStarted()
                 && QTest::qWaitFor([&] { return LocationDetector::fromSystem().classify(mnt).kind == LocationKind::Nas; }, 5000);
        }
        void toggle(int sig)
        {
            if (sig == SIGUSR2)
                frozen = !frozen;
            ::kill(pid_t(fs.processId()), sig);
            QThread::msleep(50);
        }
        ~FakeNas()
        {
            if (frozen)
                toggle(SIGUSR2);
            QProcess::execute(QStringLiteral("fusermount3"), { QStringLiteral("-u"), mnt });
            if (!fs.waitForFinished(5000)) {
                fs.kill();
                fs.waitForFinished(2000);
                QProcess::execute(QStringLiteral("fusermount3"), { QStringLiteral("-uz"), mnt });
            }
        }
    };

    bool fuseAvailable() const
    {
        return QFile::exists(QStringLiteral("/dev/fuse"))
            && !QStandardPaths::findExecutable(QStringLiteral("fusermount3")).isEmpty();
    }

    QJsonObject locationState(const QString &root) const
    {
        for (const QJsonValue &v : m_service->status().value(QStringLiteral("locations")).toArray())
            if (v.toObject().value(QStringLiteral("root")).toString() == root)
                return v.toObject();
        return {};
    }
#endif

private Q_SLOTS:
    void frozenNasIsMarkedOfflineAndComesBack()
    {
#ifndef CROW_SLOWFS_BIN
        QSKIP("built without FUSE");
#else
        if (!fuseAvailable())
            QSKIP("FUSE is not available here");
        FakeNas nas(m_many, m_root.filePath(QStringLiteral("nas-hang")));
        // Declared after the fake NAS, so it runs first: the service lets go
        // of the mount before it's unmounted, even when a check fails.
        const auto releaseFirst = qScopeGuard([this] { m_service.reset(); });
        QVERIFY(nas.ok);
        const QByteArray nasWatch = "[[watch]]\npath = \"" + nas.mnt.toUtf8() + "\"\n";
        startService(nasWatch);
        QTRY_VERIFY_WITH_TIMEOUT(session().value(QStringLiteral("made")).toInt() >= 5, 20000);

        nas.toggle(SIGUSR2); // the NAS stops answering
        QTRY_VERIFY_WITH_TIMEOUT(locationState(nas.mnt).value(QStringLiteral("offline")).toBool(), 10000);
        QCOMPARE(m_service->status().value(QStringLiteral("state")).toString(), QStringLiteral("warning"));
        QVERIFY(locationState(nas.mnt).value(QStringLiteral("reason")).toString().contains(QLatin1String("not responding")));

        // The service itself stays responsive...
        QElapsedTimer t;
        t.start();
        m_service->status();
        QVERIFY(t.elapsed() < 200);
        // ...and local folders keep working meanwhile.
        writeConfig(nasWatch + watchConfig(m_photos));
        QTRY_VERIFY_WITH_TIMEOUT(cached(m_photos + QStringLiteral("/photo-07.jpg"), 256), 20000);
        // Windows asking for files on it are not queued.
        m_service->prioritise(QStringLiteral("w"), { nas.mnt + QStringLiteral("/img-100.png") }, QString(), 128);
        QCOMPARE(m_service->status().value(QStringLiteral("queued_by_priority")).toObject()
                     .value(QStringLiteral("visible")).toInt(), 0);
        m_service->forgetClient(QStringLiteral("w"));

        nas.toggle(SIGUSR2); // back
        QTRY_VERIFY_WITH_TIMEOUT(!locationState(nas.mnt).value(QStringLiteral("offline")).toBool(), 10000);
        QVERIFY2(waitIdle(60000), QJsonDocument(m_service->status()).toJson().constData());
        int done = 0;
        for (int i = 0; i < 150; ++i)
            done += cached(QStringLiteral("%1/img-%2.png").arg(nas.mnt).arg(i, 3, 10, QLatin1Char('0')), 128) ? 1 : 0;
        QCOMPARE(done, 150);
        QCOMPARE(m_service->status().value(QStringLiteral("state")).toString(), QStringLiteral("idle"));
        m_service.reset();
#endif
    }

    void disconnectedNasIsMarkedOfflineAndComesBack()
    {
#ifndef CROW_SLOWFS_BIN
        QSKIP("built without FUSE");
#else
        if (!fuseAvailable())
            QSKIP("FUSE is not available here");
        FakeNas nas(m_many, m_root.filePath(QStringLiteral("nas-gone")));
        // Declared after the fake NAS, so it runs first: the service lets go
        // of the mount before it's unmounted, even when a check fails.
        const auto releaseFirst = qScopeGuard([this] { m_service.reset(); });
        QVERIFY(nas.ok);
        startService("[[watch]]\npath = \"" + nas.mnt.toUtf8() + "\"\n");
        QTRY_VERIFY_WITH_TIMEOUT(session().value(QStringLiteral("made")).toInt() >= 5, 20000);

        nas.toggle(SIGUSR1); // like a dead rclone or CIFS mount
        QTRY_VERIFY_WITH_TIMEOUT(locationState(nas.mnt).value(QStringLiteral("offline")).toBool(), 10000);
        const QString reason = locationState(nas.mnt).value(QStringLiteral("reason")).toString();
        QVERIFY2(reason.contains(QLatin1String("connected"), Qt::CaseInsensitive), qPrintable(reason));
        QCOMPARE(m_service->status().value(QStringLiteral("queued")).toInt(), 0);
        const QJsonObject w = m_service->status().value(QStringLiteral("watches")).toArray().at(0).toObject();
        QVERIFY(w.value(QStringLiteral("offline")).toBool());

        nas.toggle(SIGUSR1);
        QTRY_VERIFY_WITH_TIMEOUT(!locationState(nas.mnt).value(QStringLiteral("offline")).toBool(), 10000);
        QVERIFY(waitIdle(60000));
        QVERIFY(cached(nas.mnt + QStringLiteral("/img-149.png"), 128));
        m_service.reset();
#endif
    }

    void slowStorageEndToEnd()
    {
#ifndef CROW_SLOWFS_BIN
        QSKIP("built without FUSE");
#else
        if (!QFile::exists(QStringLiteral("/dev/fuse"))
            || QStandardPaths::findExecutable(QStringLiteral("fusermount3")).isEmpty())
            QSKIP("FUSE is not available here");
        const QString mnt = m_root.filePath(QStringLiteral("slowmnt"));
        QDir().mkpath(mnt);
        QProcess fs;
        fs.start(QStringLiteral(CROW_SLOWFS_BIN), { m_photos, mnt, QStringLiteral("-f"), QStringLiteral("--latency=15") });
        QVERIFY(fs.waitForStarted());
        QVERIFY(QTest::qWaitFor([&] { return LocationDetector::fromSystem().classify(mnt).kind == LocationKind::Nas; }, 5000));

        // Real detector: the mount is seen as network storage, so it is
        // pre-cached without precache = true.
        startService("[[watch]]\npath = \"" + mnt.toUtf8() + "\"\n");
        const bool idle = waitIdle(60000);
        const int made = session().value(QStringLiteral("made")).toInt();
        m_service.reset();
        QProcess::execute(QStringLiteral("fusermount3"), { QStringLiteral("-u"), mnt });
        fs.waitForFinished(5000);
        QVERIFY(idle);
        QCOMPARE(made, 14);
#endif
    }
};

QTEST_GUILESS_MAIN(TestThumbd)
#include "tst_thumbd.moc"
