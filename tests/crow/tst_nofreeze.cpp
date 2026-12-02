// crow-files: "Never freeze" (spec: a slow mount must never block the
// window for more than 100 ms). Every check the window's thread makes about
// a path is run against a crow-slowfs mount that has been frozen, like a
// NAS that went away: each must answer within 100 ms. A temp directory and
// a FUSE mount only; skipped without FUSE.

#include "DirectoryModel.h"
#include "SearchModel.h"
#include "FileOperations.h"
#include "FolderChanges.h"
#include "FolderMemory.h"
#include "FolderPoller.h"
#include "Location.h"
#include "Platform.h"
#include "QuickStat.h"
#include "SidebarStatus.h"
#include "AppHealth.h"
#include "LocationHealth.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonObject>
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
    bool m_offline = false;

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

    void setOffline(bool offline)
    {
        if (m_offline != offline) {
            ::kill(pid_t(m_slowfs.processId()), SIGUSR1);
            m_offline = offline;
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
        // Remembered folders go here, never into the real cache.
        qputenv("XDG_CACHE_HOME", QFile::encodeName(m_root.filePath(QStringLiteral("cache"))));
        QVERIFY(crow::folderMemoryDir().startsWith(m_root.path()));
        m_backing = m_root.filePath(QStringLiteral("backing"));
        m_mount = m_root.filePath(QStringLiteral("mnt"));
        QDir().mkpath(m_mount);
        for (const char *p : { "Photos/a.jpg", "Photos/b.jpg", "Photos/Sub/c.jpg", "Photos/Deep/More/d.jpg",
                               "Other/e.jpg", "Poll/one.txt", "Pngs/one.png", "Pngs/two.png", "Pngs/notes.txt",
                               "MoveA/one.txt", "MoveA/two.txt", "MoveA/keep.txt", "MoveB/there.txt" })
            touch(m_backing + QLatin1Char('/') + QLatin1String(p));
        m_slowfs.start(QStringLiteral(CROW_SLOWFS_BIN), { m_backing, m_mount, QStringLiteral("--latency=0"),
                                                          QStringLiteral("--op-log=") + m_root.filePath(QStringLiteral("ops.log")),
                                                          QStringLiteral("-f") });
        QVERIFY(m_slowfs.waitForStarted());
        QVERIFY(QTest::qWaitFor([&] { return QFileInfo::exists(m_mount + QStringLiteral("/Photos")); }, 10000));
        QVERIFY(crow::isNetworkPath(m_mount + QStringLiteral("/Photos")));
    }

    void cleanupTestCase()
    {
        setFrozen(false); // a frozen mount can't be unmounted cleanly
        setOffline(false);
        if (m_slowfs.state() == QProcess::Running) {
            QProcess::execute(QStringLiteral("fusermount3"), { QStringLiteral("-u"), QStringLiteral("-z"), m_mount });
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

        // Telling where a path is never looks at the mount (not even its
        // top folder, which the shortcut-following must step over).
        quick("isNetworkPath", [&] { QVERIFY(crow::isNetworkPath(m_mount + QStringLiteral("/Photos/Brand/New"))); });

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

    // Listing a Drive/NAS folder reads no file contents. GIO peeks inside
    // any file whose name leaves its type open (every .png) when asked for
    // the full type or the icon: on Drive that was a download per file, and
    // a folder of 200 PNGs took minutes to appear.
    void listingReadsNoFiles()
    {
        QFile ops(m_root.filePath(QStringLiteral("ops.log")));
        QVERIFY(ops.open(QIODevice::ReadWrite | QIODevice::Truncate));
        DirectoryModel model;
        model.setPath(m_mount + QStringLiteral("/Pngs"));
        QTRY_VERIFY_WITH_TIMEOUT(!model.loading() && model.count() == 3, 5000);
        const int row = model.indexOfName(QStringLiteral("one.png"));
        QVERIFY(row >= 0);
        const QModelIndex index = model.index(row);
        QCOMPARE(model.data(index, DirectoryModel::ContentTypeRole).toString(), QStringLiteral("image/png"));
        QVERIFY(!model.data(index, DirectoryModel::IconSourceRole).toString().isEmpty());
        QVERIFY(!model.data(index, DirectoryModel::TypeDescriptionRole).toString().isEmpty());
        const QByteArray log = ops.readAll();
        QVERIFY2(!log.contains("\topen\t") && !log.contains("\tread\t"), log.constData());
        QVERIFY(log.contains("\treaddir\t")); // the log does work
    }

    // A saved search on Drive/NAS (phase 5 step 2: pictures, any name)
    // walks it the same way: types from names, nothing opened or read.
    void searchReadsNoFiles()
    {
        QFile ops(m_root.filePath(QStringLiteral("ops.log")));
        QVERIFY(ops.open(QIODevice::ReadWrite | QIODevice::Truncate));
        SearchModel model;
        model.setRecursion(QStringLiteral("always"));
        model.setTypeFilter(QStringLiteral("pictures"));
        model.setRootLocation(m_mount + QStringLiteral("/Pngs"));
        model.setQuery(QStringLiteral("*"));
        QTRY_COMPARE_WITH_TIMEOUT(model.count(), 2, 5000); // one.png, two.png; not notes.txt
        QTRY_VERIFY_WITH_TIMEOUT(!model.searching(), 5000);
        QCOMPARE(model.count(), 2);
        const QByteArray log = ops.readAll();
        QVERIFY2(!log.contains("\topen\t") && !log.contains("\tread\t"), log.constData());
        QVERIFY(log.contains("\treaddir\t"));
    }

    // Spec, "Sidebar indicators": reachability for Drive/NAS entries,
    // thumbnail progress for watched folders.
    void sidebarIndicators()
    {
        crow::SidebarStatus &status = crow::SidebarStatus::instance();
        QSignalSpy changed(&status, &crow::SidebarStatus::changed);

        // A watched (local) folder: progress from crow-thumbd's status.
        const QString watched = m_backing + QStringLiteral("/Photos");
        const auto serviceSays = [&](int files, int queued, bool scanning) {
            QJsonObject w { { QStringLiteral("path"), watched }, { QStringLiteral("files"), files },
                            { QStringLiteral("queued"), queued }, { QStringLiteral("scanning"), scanning } };
            status.setServiceStatus({ { QStringLiteral("watches"), QJsonArray { w } } });
        };
        serviceSays(200, 50, false);
        QVariantMap info = status.info(watched);
        QCOMPARE(info.value(QStringLiteral("badge")).toString(), QStringLiteral("75%"));
        QVERIFY(info.value(QStringLiteral("tooltip")).toString().contains(QStringLiteral("150 of 200 ready")));
        QCOMPARE(status.info(watched + QStringLiteral("/Sub")).value(QStringLiteral("badge")).toString(),
                 QStringLiteral("75%")); // inside it too
        QCOMPARE(status.info(m_backing + QStringLiteral("/Other")).value(QStringLiteral("badge")).toString(), QString());
        serviceSays(200, 0, false);
        info = status.info(watched);
        QCOMPARE(info.value(QStringLiteral("badge")).toString(), QString()); // local and done: nothing
        QVERIFY(info.value(QStringLiteral("tooltip")).toString().contains(QStringLiteral("all 200 ready")));
        QTRY_VERIFY(changed.count() > 0);

        // A Drive/NAS entry: checked in the background, then a dot.
        const QString remote = m_mount + QStringLiteral("/Other");
        quick("info (first look)", [&] { info = status.info(remote); });
        QVERIFY(info.value(QStringLiteral("network")).toBool());
        QTRY_COMPARE_WITH_TIMEOUT(status.info(remote).value(QStringLiteral("level")).toString(), QStringLiteral("ok"), 5000);
        QCOMPARE(status.info(remote).value(QStringLiteral("badge")).toString(), QStringLiteral("•"));

        // Gone: says offline (here prompted at once; the sidebar's own
        // check comes round every 30 s).
        setOffline(true);
        auto back = qScopeGuard([&] { setOffline(false); });
        crow::locationHealth().probe(m_mount, crow::LocationKind::Nas);
        QTRY_COMPARE_WITH_TIMEOUT(status.info(remote).value(QStringLiteral("badge")).toString(), QStringLiteral("offline"),
                                  10000); // the check allows 4 s; a loaded machine needs headroom
        quick("info (offline)", [&] { info = status.info(remote); });
        QVERIFY(info.value(QStringLiteral("tooltip")).toString().contains(QStringLiteral("Can't reach")));
        back.dismiss();
        setOffline(false);
        QTRY_COMPARE_WITH_TIMEOUT(status.info(remote).value(QStringLiteral("level")).toString(), QStringLiteral("ok"), 10000);
        status.setServiceStatus({});
    }

    // Spec, "Offline handling": an offline location shows as unavailable,
    // with what it last contained (and so its cached thumbnails).
    // A move between two open NAS folders shows in both at once, not at the
    // next poll (10 s): the NAS did it in a blink, but the windows looked as
    // if nothing had happened.
    void movesShowAtOnceInOpenFolders()
    {
        const QString a = m_mount + QStringLiteral("/MoveA");
        const QString b = m_mount + QStringLiteral("/MoveB");
        DirectoryModel from;
        DirectoryModel to;
        from.setPath(a);
        to.setPath(b);
        QTRY_VERIFY_WITH_TIMEOUT(!from.loading() && from.count() == 3, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(!to.loading() && to.count() == 1, 5000);

        FileOperations ops;
        QElapsedTimer took;
        took.start();
        ops.move({ a + QStringLiteral("/one.txt") }, b);
        QTRY_VERIFY_WITH_TIMEOUT(from.indexOfName(QStringLiteral("one.txt")) < 0
                                     && to.indexOfName(QStringLiteral("one.txt")) >= 0, 5000);
        QVERIFY2(took.elapsed() < 3000, qPrintable(QString::number(took.elapsed())));
        QCOMPARE(from.count(), 2);
        QCOMPARE(to.count(), 2);

        // A rename in place, and a delete.
        took.restart();
        ops.rename(a + QStringLiteral("/two.txt"), QStringLiteral("renamed.txt"));
        QTRY_VERIFY_WITH_TIMEOUT(from.indexOfName(QStringLiteral("renamed.txt")) >= 0
                                     && from.indexOfName(QStringLiteral("two.txt")) < 0, 5000);
        ops.deletePermanently({ b + QStringLiteral("/there.txt") });
        QTRY_VERIFY_WITH_TIMEOUT(to.indexOfName(QStringLiteral("there.txt")) < 0, 5000);
        QVERIFY2(took.elapsed() < 3000, qPrintable(QString::number(took.elapsed())));

        // Pasting a batch onto a NAS folder: its clashes come from one
        // listing, the same answer as checking each.
        {
            Platform platform;
            const QStringList pasted { a + QStringLiteral("/keep.txt"), m_root.filePath(QStringLiteral("x/one.txt")),
                                       m_root.filePath(QStringLiteral("x/new1.txt")), m_root.filePath(QStringLiteral("x/new2.txt")) };
            QCOMPARE(platform.collisions(pasted, b), QStringList { QStringLiteral("one.txt") });
            QCOMPARE(platform.collisions(pasted, a), QStringList()); // keep.txt onto itself: no clash
            QCOMPARE(platform.collisions(pasted.mid(1, 1), b), QStringList { QStringLiteral("one.txt") }); // one: checked alone
        }

        // What an operation touched, as told to the folders.
        FileOperationRequest request;
        request.kind = FileOperationRequest::Move;
        request.sources = { QStringLiteral("/n/a/x.jpg") };
        request.destination = QStringLiteral("/n/b/");
        FileOperationResult result;
        result.transfers.append({ QStringLiteral("/n/a/x.jpg"), QStringLiteral("/n/b/x.jpg"), false, true, true });
        QCOMPARE(crow::FolderChanges::touchedPaths(request, result),
                 (QStringList { QStringLiteral("/n/a/x.jpg"), QStringLiteral("/n/b"), QStringLiteral("/n/b/x.jpg") }));
    }

    void offlineFolderShowsWhatWasThere()
    {
        const QString photos = m_mount + QStringLiteral("/Photos");
        crow::waitForFolderMemory();
        const qsizetype rememberedBefore = QDir(crow::folderMemoryDir()).entryList(QDir::Files).size();
        {
            DirectoryModel model;
            model.setPath(photos);
            QTRY_VERIFY_WITH_TIMEOUT(!model.loading() && model.count() == 4, 5000);
            QVERIFY(model.errorMessage().isEmpty());
        }
        crow::waitForFolderMemory();
        QCOMPARE(QDir(crow::folderMemoryDir()).entryList(QDir::Files).size(), rememberedBefore + 1);

        setOffline(true);
        auto back = qScopeGuard([&] { setOffline(false); });
        DirectoryModel model;
        quick("setPath (offline)", [&] { model.setPath(photos); });
        QTRY_VERIFY_WITH_TIMEOUT(model.errorMessage().contains(QStringLiteral("showing what was here")), 5000);
        QCOMPARE(model.count(), 4);
        QVERIFY(model.indexOfName(QStringLiteral("a.jpg")) >= 0);
        QVERIFY(!model.loading());

        // Never opened before: says so, shows nothing.
        DirectoryModel other;
        quick("setPath (offline, new)", [&] { other.setPath(m_mount + QStringLiteral("/Other")); });
        QTRY_VERIFY_WITH_TIMEOUT(other.errorMessage().contains(QStringLiteral("not opened before")), 5000);
        QCOMPARE(other.count(), 0);

        // Back online: both list for real again by themselves.
        back.dismiss();
        setOffline(false);
        QTRY_VERIFY_WITH_TIMEOUT(model.errorMessage().isEmpty() && !model.loading() && model.count() == 4, 15000);
        QTRY_VERIFY_WITH_TIMEOUT(other.errorMessage().isEmpty() && !other.loading() && other.count() == 1, 15000);
    }

    void frozenLocationShowsOfflineAndRecovers()
    {
        const QString photos = m_mount + QStringLiteral("/Photos");
        {
            DirectoryModel seen; // visited once, so remembered
            seen.setPath(photos);
            QTRY_VERIFY_WITH_TIMEOUT(!seen.loading() && seen.count() == 4, 5000);
        }
        crow::waitForFolderMemory();
        DirectoryModel open; // already showing when the location freezes
        open.setPath(photos + QStringLiteral("/Sub"));
        QTRY_VERIFY_WITH_TIMEOUT(!open.loading() && open.count() == 1, 5000);

        setFrozen(true);
        auto unfreeze = qScopeGuard([&] { setFrozen(false); });
        DirectoryModel model;
        quick("setPath (frozen)", [&] { model.setPath(photos); });
        // Quiet for a few seconds: what was here last time shows while it waits.
        QTRY_VERIFY_WITH_TIMEOUT(model.errorMessage().startsWith(QStringLiteral("Still waiting")) && model.count() == 4,
                                 8000);
        QVERIFY(model.loading());
        // Meanwhile the location is checked and found dead.
        QTRY_VERIFY_WITH_TIMEOUT(model.errorMessage().contains(QStringLiteral("is offline — showing what was here")),
                                 15000);
        QCOMPARE(model.count(), 4);
        QVERIFY(!model.loading());
        QVERIFY2(open.errorMessage().contains(QStringLiteral("is offline")), qPrintable(open.errorMessage()));
        QCOMPARE(open.count(), 1);

        // Known to be offline: another folder there isn't listed at all.
        DirectoryModel next;
        quick("setPath (known offline)", [&] { next.setPath(photos + QStringLiteral("/Deep")); });
        QVERIFY(!next.loading());
        QVERIFY(next.errorMessage().contains(QStringLiteral("offline")));

        unfreeze.dismiss();
        setFrozen(false);
        QTRY_VERIFY_WITH_TIMEOUT(model.errorMessage().isEmpty() && !model.loading() && model.count() == 4, 15000);
        QTRY_VERIFY_WITH_TIMEOUT(open.errorMessage().isEmpty() && open.count() == 1, 15000);
        QTRY_VERIFY_WITH_TIMEOUT(next.errorMessage().isEmpty() && next.count() == 1, 15000);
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
