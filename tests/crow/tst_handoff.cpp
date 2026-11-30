// crow-files: the app's side of "Hand off, don't decode". Files on a slow
// mount (crow-slowfs, which counts as a NAS) get their thumbnails from the
// cache or from a real crow-thumbd process, and the app itself never reads
// them. Runs only inside bin/crow-sandbox (see crow/CMakeLists.txt): its own
// cache and a private bus that starts nothing by itself.

#include "ThumbHandoff.h"
#include "ThumbnailProvider.h"

#include <QColor>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QProcess>
#include <QQuickImageResponse>
#include <QQuickTextureFactory>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

namespace {

void writeImage(const QString &path, QColor color)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QImage image(640, 480, QImage::Format_RGB32);
    image.fill(color);
    QVERIFY(image.save(path, "jpg"));
}

struct Answer
{
    bool finished = false;
    QImage image;
    QString error;
    qint64 ms = 0;
};

} // namespace

class TestHandoff : public QObject
{
    Q_OBJECT

    QTemporaryDir m_root;
    QString m_backing, m_mount, m_readLog;
    QProcess m_slowfs;
    std::unique_ptr<QProcess> m_thumbd;

    QString idFor(const QString &path) const
    {
        const QFileInfo info(path); // a listing's stat, as the view has
        const QString source = Thumbnails().source(path, info.lastModified(), info.size());
        return source.mid(QStringLiteral("image://thumbnail/").size());
    }

    Answer request(const QString &path, int size = 128, int timeoutMs = 20000)
    {
        ThumbnailProvider provider;
        QElapsedTimer timer;
        timer.start();
        QQuickImageResponse *response = provider.requestImageResponse(idFor(path), QSize(size, size));
        QSignalSpy spy(response, &QQuickImageResponse::finished);
        Answer a;
        a.finished = spy.count() > 0 || spy.wait(timeoutMs);
        a.ms = timer.elapsed();
        a.error = response->errorString();
        if (a.finished && a.error.isEmpty()) {
            std::unique_ptr<QQuickTextureFactory> f(response->textureFactory());
            a.image = f ? f->image() : QImage();
        }
        response->deleteLater();
        return a;
    }

    QByteArray reads() const
    {
        QFile f(m_readLog);
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    }

    void startThumbd()
    {
        m_thumbd = std::make_unique<QProcess>();
        m_thumbd->setProcessChannelMode(QProcess::ForwardedErrorChannel);
        m_thumbd->start(QString::fromLocal8Bit(qgetenv("CROW_THUMBD_BIN")), {});
        QVERIFY(m_thumbd->waitForStarted());
        QVERIFY(QTest::qWaitFor([] {
            return QDBusConnection::sessionBus().interface()->isServiceRegistered(
                QStringLiteral("io.github.RobbieUK1.CrowFiles.Thumbd"));
        }, 10000));
    }

private Q_SLOTS:
    void initTestCase()
    {
        // Refuse to run against a real session: the sandbox sets both.
        const QString cache = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
        if (!cache.contains(QStringLiteral("handoff-sandbox")) || qEnvironmentVariableIsEmpty("CROW_THUMBD_BIN"))
            QSKIP("run through ctest (bin/crow-sandbox), never on the real session");
        QVERIFY(m_root.isValid());
        // Start empty: nothing left from an earlier run may answer for this one.
        QDir(cache).removeRecursively();
        QDir(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
             + QStringLiteral("/crow-files")).removeRecursively();

        m_backing = m_root.filePath(QStringLiteral("backing"));
        m_mount = m_root.filePath(QStringLiteral("mnt"));
        m_readLog = m_root.filePath(QStringLiteral("reads.log"));
        QDir().mkpath(m_mount);
        writeImage(m_backing + QStringLiteral("/Photos/cached.jpg"), Qt::red);
        writeImage(m_backing + QStringLiteral("/Photos/stale.jpg"), Qt::green);
        writeImage(m_backing + QStringLiteral("/Photos/new.jpg"), Qt::blue);
        writeImage(m_backing + QStringLiteral("/Photos/nobody.jpg"), Qt::yellow);

        m_slowfs.start(QStringLiteral(CROW_SLOWFS_BIN),
                       { m_backing, m_mount, QStringLiteral("--latency=20"),
                         QStringLiteral("--read-log=") + m_readLog, QStringLiteral("-f") });
        QVERIFY(m_slowfs.waitForStarted());
        QVERIFY(QTest::qWaitFor([&] { return QFileInfo::exists(m_mount + QStringLiteral("/Photos")); }, 10000));

        crow::installThumbnailHandoff();
    }

    void cleanupTestCase()
    {
        if (m_thumbd) {
            m_thumbd->terminate();
            m_thumbd->waitForFinished(5000);
        }
        if (m_slowfs.state() == QProcess::Running) {
            QProcess::execute(QStringLiteral("fusermount3"), { QStringLiteral("-u"), m_mount });
            m_slowfs.waitForFinished(5000);
        }
    }

    void localFilesStayWithOmanta()
    {
        const QString local = m_root.filePath(QStringLiteral("local.jpg"));
        writeImage(local, Qt::gray);
        QVERIFY(!crow::handoffResponse(local, ThumbnailCache::Version::of(local), 128));
    }

    void cachedThumbnailWithoutReadingTheFile()
    {
        const QString path = m_mount + QStringLiteral("/Photos/cached.jpg");
        QImage thumb(128, 96, QImage::Format_RGB32);
        thumb.fill(Qt::red);
        ThumbnailCache::store(path, 128, thumb);
        QFile::remove(m_readLog);

        const Answer a = request(path);
        QVERIFY(a.finished);
        QVERIFY2(a.error.isEmpty(), qPrintable(a.error));
        QCOMPARE(a.image.size(), thumb.size());
        QCOMPARE(reads(), QByteArray()); // the photo itself was never opened
    }

    void largerCachedSizeIsScaledDown()
    {
        const QString path = m_mount + QStringLiteral("/Photos/cached.jpg");
        const Answer a = request(path, 100); // bucket 128: cached above
        QVERIFY(a.error.isEmpty());
        QImage big(512, 384, QImage::Format_RGB32);
        big.fill(Qt::red);
        ThumbnailCache::store(path, 512, big);
        const Answer b = request(path, 300); // bucket 512 exactly
        QCOMPARE(b.image.size(), QSize(512, 384));
    }

    void noServiceMeansIconNotDecode()
    {
        // Nothing owns the service name and the bus starts nothing: the app
        // must give up quickly, not decode the file itself.
        QFile::remove(m_readLog);
        const Answer a = request(m_mount + QStringLiteral("/Photos/nobody.jpg"));
        QVERIFY(a.finished);
        QVERIFY(!a.error.isEmpty());
        QVERIFY(a.image.isNull());
        QVERIFY2(a.ms < 3000, qPrintable(QString::number(a.ms)));
        QCOMPARE(reads(), QByteArray());
    }

    void serviceMakesTheMissingOne()
    {
        startThumbd();
        const QString path = m_mount + QStringLiteral("/Photos/new.jpg");
        const Answer a = request(path, 128, 30000);
        QVERIFY(a.finished);
        QVERIFY2(a.error.isEmpty(), qPrintable(a.error));
        QVERIFY(!a.image.isNull());
        QVERIFY(QFileInfo::exists(ThumbnailCache::cachePathFor(path, 128)));
    }

    void staleCacheGoesToTheService()
    {
        const QString path = m_mount + QStringLiteral("/Photos/stale.jpg");
        // A thumbnail of an older version (different size stamp).
        QImage old(128, 96, QImage::Format_RGB32);
        old.fill(Qt::black);
        ThumbnailCache::Version v = ThumbnailCache::Version::of(path);
        v.size += 1;
        ThumbnailCache::store(path, 128, old, v);

        const Answer a = request(path, 128, 30000);
        QVERIFY2(a.error.isEmpty(), qPrintable(a.error));
        QVERIFY(!a.image.isNull());
        // The service's fresh one, not the black stale one.
        QVERIFY(QColor(a.image.pixel(a.image.width() / 2, a.image.height() / 2)).green() > 100);
    }
};

int main(int argc, char *argv[])
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    TestHandoff test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_handoff.moc"
