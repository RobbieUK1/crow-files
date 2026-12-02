// crow-files: "Network-safe copies" (spec, Changes to the browser for slow
// storage). omanta's own copy worker, copying to and from a crow-slowfs
// mount that drops out part-way: a brief disconnect is ridden out, a long
// one fails cleanly, and no temporary ".omanta-copy-…" folder is left
// behind. Plus the slow-transfer wording. A temp directory and a FUSE mount
// only; skipped without FUSE.

#include "FileOperationWorker.h"
#include "NetworkTransfer.h"
#include "QuickStat.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QProcess>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>

#include <atomic>
#include <csignal>
#include <thread>

class TestNetCopy : public QObject
{
    Q_OBJECT

    QTemporaryDir m_root;
    QString m_backing, m_mount, m_local, m_opLog;
    QProcess m_slowfs;
    std::atomic<bool> m_offline { false };

    void write(const QString &path, qint64 bytes)
    {
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        QByteArray chunk(64 * 1024, 'x');
        for (qint64 done = 0; done < bytes; done += chunk.size())
            f.write(chunk.constData(), std::min<qint64>(chunk.size(), bytes - done));
    }

    void setOffline(bool offline)
    {
        if (m_offline.exchange(offline) != offline)
            ::kill(pid_t(m_slowfs.processId()), SIGUSR1);
    }

    QStringList leftovers(const QString &dir) const
    {
        QStringList found;
        QDirIterator it(dir, { QStringLiteral(".omanta-copy-*") }, QDir::AllEntries | QDir::Hidden | QDir::System,
                        QDirIterator::Subdirectories);
        while (it.hasNext())
            found << it.next();
        return found;
    }

    // Runs one copy on this thread (the worker is synchronous), collecting
    // the progress lines and the outcome.
    struct Outcome
    {
        bool ok = false;
        QString error;
        QStringList progress;
    };
    Outcome copy(const QStringList &sources, const QString &destination)
    {
        FileOperationWorker worker;
        worker.prepare();
        Outcome out;
        connect(&worker, &FileOperationWorker::progressed, this,
                [&](quint64, qint64, qint64, const QString &name) { out.progress << name; }, Qt::DirectConnection);
        connect(&worker, &FileOperationWorker::succeeded, this, [&] { out.ok = true; }, Qt::DirectConnection);
        connect(&worker, &FileOperationWorker::failed, this,
                [&](quint64, const QString &message) { out.error = message; }, Qt::DirectConnection);
        FileOperationRequest request;
        request.kind = FileOperationRequest::Copy;
        request.sources = sources;
        request.destination = destination;
        request.policy = ConflictPolicy::RenameNew;
        worker.run(request, 1);
        return out;
    }

    // Drops the connection as soon as the copy has made its temporary
    // folder on the mount, and brings it back `downMs` later.
    std::thread dropAfterStaging(int downMs)
    {
        QFile::resize(m_opLog, 0);
        return std::thread([this, downMs] {
            for (int i = 0; i < 1000; ++i) {
                QFile log(m_opLog);
                if (log.open(QIODevice::ReadOnly) && log.readAll().contains("mkdir\t/In/.omanta-copy-"))
                    break;
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            setOffline(true);
            std::this_thread::sleep_for(std::chrono::milliseconds(downMs));
            setOffline(false);
        });
    }

private Q_SLOTS:
    void initTestCase()
    {
        if (!QFileInfo::exists(QStringLiteral("/dev/fuse")))
            QSKIP("no FUSE");
        QVERIFY(m_root.isValid());
        m_backing = m_root.filePath(QStringLiteral("backing"));
        m_mount = m_root.filePath(QStringLiteral("mnt"));
        m_local = m_root.filePath(QStringLiteral("local"));
        m_opLog = m_root.filePath(QStringLiteral("ops.log"));
        QDir().mkpath(m_mount);
        QDir().mkpath(m_backing + QStringLiteral("/In"));
        QDir().mkpath(m_local);
        write(m_local + QStringLiteral("/photo.jpg"), 300 * 1024);
        write(m_backing + QStringLiteral("/Out/remote.jpg"), 600 * 1024);
        m_slowfs.start(QStringLiteral(CROW_SLOWFS_BIN),
                       { m_backing, m_mount, QStringLiteral("--latency=100"), QStringLiteral("--bandwidth=512"),
                         QStringLiteral("--op-log=") + m_opLog, QStringLiteral("-f") });
        QVERIFY(m_slowfs.waitForStarted());
        QVERIFY(QTest::qWaitFor([&] { return QFileInfo::exists(m_mount + QStringLiteral("/In")); }, 10000));
        QVERIFY(crow::isNetworkPath(m_mount + QStringLiteral("/In")));
        crow::setRetryDelaysForTesting({ 1500, 1500, 1500 });
    }

    // crow-files: a move through a shortcut into a GVfs share goes to the
    // share's own path (GIO then skips GVfs's FUSE folder).
    void directFileSkipsShortcuts()
    {
        QTemporaryDir dir;
        const QString gvfs = dir.filePath(QStringLiteral("gvfs"));
        const QString share = gvfs + QStringLiteral("/smb-share:server=nas,share=plex");
        QVERIFY(QDir().mkpath(share + QStringLiteral("/Films")));
        QVERIFY(QFile::link(share, dir.filePath(QStringLiteral("Plex"))));
        qputenv("CROW_GVFS_DIR", gvfs.toUtf8());
        auto unset = qScopeGuard([] { qunsetenv("CROW_GVFS_DIR"); });
        const auto direct = [](const QString &path) {
            GFile *in = g_file_new_for_path(path.toUtf8().constData());
            GFile *out = crow::directFile(in);
            char *p = g_file_get_path(out);
            const QString result = QString::fromUtf8(p);
            g_free(p);
            g_object_unref(out);
            g_object_unref(in);
            return result;
        };
        QCOMPARE(direct(dir.filePath(QStringLiteral("Plex/Films/a.mkv"))), share + QStringLiteral("/Films/a.mkv"));
        QCOMPARE(direct(share + QStringLiteral("/Films")), share + QStringLiteral("/Films")); // already direct
        QCOMPARE(direct(m_local + QStringLiteral("/photo.jpg")), m_local + QStringLiteral("/photo.jpg")); // not a share
    }

    void cleanupTestCase()
    {
        setOffline(false);
        if (m_slowfs.state() == QProcess::Running) {
            QProcess::execute(QStringLiteral("fusermount3"), { QStringLiteral("-u"), QStringLiteral("-z"), m_mount });
            m_slowfs.waitForFinished(5000);
        }
    }

    void briefDisconnectIsRiddenOut()
    {
        std::thread drop = dropAfterStaging(800);
        const Outcome out = copy({ m_local + QStringLiteral("/photo.jpg") }, m_mount + QStringLiteral("/In"));
        drop.join();
        QVERIFY2(out.ok, qPrintable(out.error));
        QCOMPARE(QFileInfo(m_backing + QStringLiteral("/In/photo.jpg")).size(), 300 * 1024);
        bool sawRetry = false;
        for (const QString &line : out.progress)
            sawRetry = sawRetry || crow::isRetryNote(line);
        QVERIFY(sawRetry);
        // The interrupted attempt's temporary folder is gone too.
        QVERIFY2(leftovers(m_backing).isEmpty(), qPrintable(leftovers(m_backing).join(QLatin1Char('\n'))));
    }

    void longDisconnectFailsCleanly()
    {
        setOffline(true);
        auto back = qScopeGuard([&] { setOffline(false); });
        crow::setRetryDelaysForTesting({ 200, 200 });
        auto restore = qScopeGuard([] { crow::setRetryDelaysForTesting({ 1500, 1500, 1500 }); });
        const Outcome out = copy({ m_local + QStringLiteral("/photo.jpg") }, m_mount + QStringLiteral("/In/Later"));
        QVERIFY(!out.ok);
        QVERIFY(!out.error.isEmpty());
        back.dismiss();
        setOffline(false);
        QVERIFY(!QFileInfo::exists(m_backing + QStringLiteral("/In/Later/photo.jpg")));
        QVERIFY(leftovers(m_backing).isEmpty());
    }

    void downloadRetriesToo()
    {
        // From the "NAS" to a local folder, dropping out part-way through
        // the (bandwidth-capped) read.
        const QString dest = m_local + QStringLiteral("/Down");
        QDir().mkpath(dest);
        std::thread drop([this] {
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            setOffline(true);
            std::this_thread::sleep_for(std::chrono::milliseconds(800));
            setOffline(false);
        });
        const Outcome out = copy({ m_mount + QStringLiteral("/Out/remote.jpg") }, dest);
        drop.join();
        QVERIFY2(out.ok, qPrintable(out.error));
        QCOMPARE(QFileInfo(dest + QStringLiteral("/remote.jpg")).size(), 600 * 1024);
        QVERIFY(leftovers(m_local).isEmpty());
    }

    void localCopiesAreNotRetried()
    {
        // A local failure is reported at once, as before.
        const Outcome out = copy({ m_local + QStringLiteral("/missing.jpg") }, m_local + QStringLiteral("/Down"));
        QVERIFY(!out.ok);
        for (const QString &line : out.progress)
            QVERIFY(!crow::isRetryNote(line));
    }

    void slowAndStalledAreWorded()
    {
        crow::TransferPace pace;
        QStringList changes;
        pace.setOnChange([&](const QString &text) { changes << text; });
        pace.start(true, { .windowMs = 1000, .slowBytesPerSec = 1000000, .stalledMs = 2500 });
        QCOMPARE(pace.describe(QStringLiteral("a.jpg"), 1000), QStringLiteral("a.jpg"));
        QTest::qWait(1200);
        QVERIFY2(pace.describe(QStringLiteral("a.jpg"), 2000).contains(QStringLiteral("slow connection")),
                 qPrintable(pace.describe(QStringLiteral("a.jpg"), 2000)));
        // No progress at all: the timer re-words it by itself.
        QTRY_VERIFY_WITH_TIMEOUT(!changes.isEmpty() && changes.last().contains(QStringLiteral("no progress for")),
                                 4000);
        // While a retry is pending, its own words stand.
        const QString retry = crow::retryNote(QStringLiteral("a.jpg"), 5, 1, 4);
        QCOMPARE(pace.describe(retry, 2000), retry);

        crow::TransferPace local;
        local.start(false);
        QTest::qWait(50);
        QCOMPARE(local.describe(QStringLiteral("b.jpg"), 0), QStringLiteral("b.jpg"));
    }
};

int main(int argc, char *argv[])
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    TestNetCopy test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_netcopy.moc"
