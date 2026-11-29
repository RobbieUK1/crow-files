// crow-files: the slow-storage simulator does what it claims, so later tests
// that rely on it (thumbnail hand-off, the freeze check) can trust it.
//
// Mounts only a temp directory. Skips when FUSE is unavailable (no
// /dev/fuse or fusermount3), so a container build still passes.

#include "LocationDetector.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>

#include <atomic>
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

namespace {

bool isMounted(const QString &mountPoint)
{
    QFile file(QStringLiteral("/proc/self/mountinfo"));
    if (!file.open(QIODevice::ReadOnly))
        return false;
    const auto mounts = crow::LocationDetector::parseMountInfo(file.readAll());
    for (const auto &m : mounts)
        if (m.mountPoint == mountPoint && m.fsType == QLatin1String("fuse.crow-slowfs"))
            return true;
    return false;
}

// stat() on the mount, returning errno (0 on success) and how long it took.
std::pair<int, qint64> timedStat(const QString &path)
{
    QElapsedTimer timer;
    timer.start();
    struct stat st {};
    const int r = ::stat(QFile::encodeName(path).constData(), &st);
    return { r == 0 ? 0 : errno, timer.elapsed() };
}

} // namespace

class TestSlowFs : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_dir;
    QString m_backing, m_mount;
    QProcess m_fs;

    bool mount(const QStringList &options)
    {
        m_fs.setProgram(QStringLiteral(CROW_SLOWFS_BIN));
        m_fs.setArguments(QStringList { m_backing, m_mount, QStringLiteral("-f") } + options);
        m_fs.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        m_fs.start();
        if (!m_fs.waitForStarted(5000))
            return false;
        for (int i = 0; i < 100 && !isMounted(m_mount); ++i)
            QThread::msleep(50);
        return isMounted(m_mount);
    }

    void unmount()
    {
        if (m_fs.state() == QProcess::NotRunning)
            return;
        // Never leave it hung: fusermount would wait on it.
        QProcess::execute(QStringLiteral("fusermount3"), { QStringLiteral("-u"), m_mount });
        if (!m_fs.waitForFinished(5000)) {
            m_fs.kill();
            m_fs.waitForFinished(2000);
            QProcess::execute(QStringLiteral("fusermount3"), { QStringLiteral("-uz"), m_mount });
        }
    }

    void signal(int sig) { ::kill(pid_t(m_fs.processId()), sig); QThread::msleep(100); }

private Q_SLOTS:
    void initTestCase()
    {
        if (!QFile::exists(QStringLiteral("/dev/fuse"))
            || QStandardPaths::findExecutable(QStringLiteral("fusermount3")).isEmpty())
            QSKIP("FUSE is not available here");
        QVERIFY(m_dir.isValid());
        m_backing = m_dir.filePath(QStringLiteral("backing"));
        m_mount = m_dir.filePath(QStringLiteral("mnt"));
        QVERIFY(QDir().mkpath(m_backing + QStringLiteral("/sub")));
        QVERIFY(QDir().mkpath(m_mount));
        for (int i = 0; i < 20; ++i) {
            QFile f(QStringLiteral("%1/sub/file%2.txt").arg(m_backing).arg(i));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(QByteArray(4096, 'x'));
        }
    }

    void cleanup() { unmount(); }

    void mirrorsAndDelays()
    {
        QVERIFY(mount({ QStringLiteral("--latency=150") }));
        const auto [err, ms] = timedStat(m_mount + QStringLiteral("/sub/file3.txt"));
        QCOMPARE(err, 0);
        QVERIFY2(ms >= 140, qPrintable(QStringLiteral("only %1 ms").arg(ms)));
        QCOMPARE(QDir(m_mount + QStringLiteral("/sub")).entryList(QDir::Files).size(), 20);

        // Writes land in the backing directory.
        QFile out(m_mount + QStringLiteral("/sub/new.txt"));
        QVERIFY(out.open(QIODevice::WriteOnly));
        out.write("hello");
        out.close();
        QVERIFY(QFile::exists(m_backing + QStringLiteral("/sub/new.txt")));
        QFile::remove(m_backing + QStringLiteral("/sub/new.txt"));
    }

    void injectsFailures()
    {
        QVERIFY(mount({ QStringLiteral("--latency=0"), QStringLiteral("--fail-rate=0.5"),
                        QStringLiteral("--seed=7") }));
        int failures = 0;
        for (int i = 0; i < 40; ++i) {
            // A new name each time: the kernel caches lookups it has seen.
            if (timedStat(QStringLiteral("%1/sub/missing%2").arg(m_mount).arg(i)).first == EIO)
                ++failures;
        }
        QVERIFY2(failures > 5 && failures < 35, qPrintable(QString::number(failures)));
    }

    void offlineFailsFast()
    {
        QVERIFY(mount({ QStringLiteral("--latency=0"), QStringLiteral("-oattr_timeout=0,entry_timeout=0") }));
        signal(SIGUSR1);
        const auto [err, ms] = timedStat(m_mount + QStringLiteral("/sub/file1.txt"));
        QCOMPARE(err, ENOTCONN);
        QVERIFY(ms < 1000);
        signal(SIGUSR1);
        QCOMPARE(timedStat(m_mount + QStringLiteral("/sub/file1.txt")).first, 0);
    }

    void hangBlocksUntilReleased()
    {
        QVERIFY(mount({ QStringLiteral("--latency=0"), QStringLiteral("-oattr_timeout=0,entry_timeout=0") }));
        signal(SIGUSR2);
        std::atomic<bool> done { false };
        std::atomic<int> result { -1 };
        std::thread worker([&] {
            result = timedStat(m_mount + QStringLiteral("/sub/file2.txt")).first;
            done = true;
        });
        QThread::msleep(600);
        const bool blocked = !done;
        signal(SIGUSR2); // release before asserting, so the thread can finish
        worker.join();
        QVERIFY2(blocked, "stat returned while the mount was hung");
        QCOMPARE(int(result), 0);
    }

    void stoppingWhileHungDoesNotStick()
    {
        QVERIFY(mount({ QStringLiteral("--latency=0"), QStringLiteral("-oattr_timeout=0,entry_timeout=0") }));
        signal(SIGUSR2);
        std::atomic<bool> done { false };
        std::thread worker([&] {
            timedStat(m_mount + QStringLiteral("/sub/file4.txt"));
            done = true;
        });
        QThread::msleep(300);
        m_fs.terminate();
        const bool exited = m_fs.waitForFinished(5000);
        if (!exited)
            signal(SIGUSR2); // rescue the worker so the suite can't wedge
        worker.join();
        QVERIFY2(exited, "crow-slowfs did not exit while hung");
        QVERIFY(done);
        QProcess::execute(QStringLiteral("fusermount3"), { QStringLiteral("-uz"), m_mount });
    }

    void detectedAsNetworkStorage()
    {
        QVERIFY(mount({ QStringLiteral("--latency=0") }));
        const auto info = crow::LocationDetector::fromSystem().classify(m_mount + QStringLiteral("/sub"));
        QCOMPARE(int(info.kind), int(crow::LocationKind::Nas));
    }
};

QTEST_GUILESS_MAIN(TestSlowFs)
#include "tst_slowfs.moc"
