// crow-files: "Never freeze" (spec: a slow mount must never block the
// window for more than 100 ms). Every check the window's thread makes about
// a path is run against a crow-slowfs mount that has been frozen, like a
// NAS that went away: each must answer within 100 ms. A temp directory and
// a FUSE mount only; skipped without FUSE.

#include "DirectoryModel.h"
#include "FolderPoller.h"
#include "Location.h"
#include "Platform.h"
#include "QuickStat.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QProcess>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <csignal>

class TestNoFreeze : public QObject
{
    Q_OBJECT

    QTemporaryDir m_root;
    QString m_backing, m_mount;
    QProcess m_slowfs;
    bool m_frozen = false;

    void touch(const QString &path)
    {
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("x");
    }

    void setFrozen(bool frozen)
    {
        if (m_frozen != frozen) {
            ::kill(pid_t(m_slowfs.processId()), SIGUSR2);
            m_frozen = frozen;
        }
    }

    // `what` must answer within 100 ms (a little slack for a loaded machine).
    template<typename F>
    void quick(const char *what, F &&call)
    {
        QElapsedTimer t;
        t.start();
        call();
        const qint64 ms = t.elapsed();
        QVERIFY2(ms < 150, qPrintable(QStringLiteral("%1 took %2 ms").arg(QLatin1String(what)).arg(ms)));
    }

private Q_SLOTS:
    void initTestCase()
    {
        if (!QFileInfo::exists(QStringLiteral("/dev/fuse")))
            QSKIP("no FUSE");
        QVERIFY(m_root.isValid());
        m_backing = m_root.filePath(QStringLiteral("backing"));
        m_mount = m_root.filePath(QStringLiteral("mnt"));
        QDir().mkpath(m_mount);
        for (const char *p : { "Photos/a.jpg", "Photos/b.jpg", "Photos/Sub/c.jpg", "Photos/Deep/More/d.jpg",
                               "Other/e.jpg", "Poll/one.txt" })
            touch(m_backing + QLatin1Char('/') + QLatin1String(p));
        m_slowfs.start(QStringLiteral(CROW_SLOWFS_BIN), { m_backing, m_mount, QStringLiteral("--latency=0"),
                                                          QStringLiteral("-f") });
        QVERIFY(m_slowfs.waitForStarted());
        QVERIFY(QTest::qWaitFor([&] { return QFileInfo::exists(m_mount + QStringLiteral("/Photos")); }, 10000));
        QVERIFY(crow::isNetworkPath(m_mount + QStringLiteral("/Photos")));
    }

    void cleanupTestCase()
    {
        setFrozen(false); // a frozen mount can't be unmounted cleanly
        if (m_slowfs.state() == QProcess::Running) {
            QProcess::execute(QStringLiteral("fusermount3"), { QStringLiteral("-u"), m_mount });
            m_slowfs.waitForFinished(5000);
        }
    }

    void answersWhileReachable()
    {
        QCOMPARE(crow::pathKind(m_mount + QStringLiteral("/Photos")), crow::PathKind::Folder);
        QCOMPARE(crow::pathKind(m_mount + QStringLiteral("/Photos/a.jpg")), crow::PathKind::File);
        QCOMPARE(crow::pathKind(m_mount + QStringLiteral("/Photos/nope")), crow::PathKind::Missing);
        QCOMPARE(crow::pathKind(m_backing + QStringLiteral("/Photos")), crow::PathKind::Folder); // local
        Platform platform;
        QVERIFY(platform.isNavigable(m_mount + QStringLiteral("/Photos")));
        QVERIFY(!platform.isNavigable(m_mount + QStringLiteral("/Photos/a.jpg")));
    }

    void frozenMountNeverBlocks()
    {
        setFrozen(true);
        auto unfreeze = qScopeGuard([&] { setFrozen(false); });
        // Paths never looked at before, so nothing is answered from a cache.
        const QString sub = m_mount + QStringLiteral("/Photos/Deep/More");
        const QString file = m_mount + QStringLiteral("/Other/e.jpg");
        Platform platform;

        bool navigable = false, isDir = true, exists = false;
        quick("isNavigable", [&] { navigable = platform.isNavigable(sub); });
        QVERIFY(navigable); // unanswered: open it, the view reports the trouble
        quick("isDir", [&] { isDir = platform.isDir(file); });
        QVERIFY(!isDir);
        quick("exists", [&] { exists = platform.exists(file); });
        QVERIFY(exists);
        QString parent;
        quick("parentPath", [&] { parent = platform.parentPath(sub); });
        QCOMPARE(parent, m_mount + QStringLiteral("/Photos/Deep"));
        bool same = false, other = true;
        quick("sameFilesystem", [&] { same = platform.sameFilesystem(file, sub); });
        QVERIFY(same);
        quick("sameFilesystem (local)", [&] { other = platform.sameFilesystem(file, m_root.path()); });
        QVERIFY(!other);

        // Opening a frozen folder: the listing waits in the background.
        DirectoryModel model;
        quick("DirectoryModel::setPath", [&] { model.setPath(sub); });
        quick("DirectoryModel::reload", [&] { model.reload(); });
        quick("DirectoryModel::setPath (parent)", [&] { model.setPath(m_mount + QStringLiteral("/Photos/Deep")); });
        quick("DirectoryModel::setPath (away)", [&] { model.setPath(m_root.path()); });
    }

    void pollerSeesChangesAndNeverPilesUp()
    {
        const QString folder = m_mount + QStringLiteral("/Poll");
        QStringList shown = { QStringLiteral("one.txt") };
        QStringList refreshed;
        crow::FolderPoller poller(folder, [&] { return shown; },
                                  [&](const QString &name) { refreshed.append(name); }, nullptr, 3600000);

        touch(m_backing + QStringLiteral("/Poll/two.txt"));
        QFile::remove(m_backing + QStringLiteral("/Poll/one.txt"));
        poller.pollNow();
        QTRY_COMPARE_WITH_TIMEOUT(refreshed.size(), 2, 5000);
        QVERIFY(refreshed.contains(QStringLiteral("two.txt"))); // appeared
        QVERIFY(refreshed.contains(QStringLiteral("one.txt"))); // gone

        // Frozen: polling returns at once, and stuck listings don't pile up.
        refreshed.clear();
        setFrozen(true);
        auto unfreeze = qScopeGuard([&] { setFrozen(false); });
        quick("pollNow", [&] { poller.pollNow(); });
        quick("pollNow again", [&] { poller.pollNow(); });
        QTest::qWait(200);
        QVERIFY(refreshed.isEmpty());
    }
};

int main(int argc, char *argv[])
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    TestNoFreeze test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_nofreeze.moc"
