// crow-files: location detection, from made-up mount tables only.

#include "LocationDetector.h"
#include "RcloneMountCheck.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

using crow::LocationDetector;
using crow::LocationKind;

namespace {

// Shaped like real /proc/self/mountinfo lines, including optional fields and
// an escaped space.
const QByteArray kMountInfo =
    "22 1 259:2 / / rw,relatime shared:1 - ext4 /dev/nvme0n1p2 rw\n"
    "30 22 0:40 / /home rw,relatime shared:2 - btrfs /dev/nvme0n1p3 rw\n"
    "918 30 0:142 / /home/me/GoogleDrive rw,nosuid,nodev,relatime shared:893 - fuse.rclone gdrive: rw,user_id=1000\n"
    "919 30 0:143 / /home/me/Drive\\040Photos rw shared:894 - fuse.rclone gdrive-photos:eBay/Photos rw\n"
    "920 30 0:144 / /home/me/Backup rw shared:895 - fuse.rclone b2:bucket rw\n"
    "921 30 0:145 / /home/me/Aliased rw shared:896 - fuse.rclone shortcut: rw\n"
    "922 30 0:146 / /home/me/Secret rw shared:897 - fuse.rclone secret: rw\n"
    "923 22 0:50 / /mnt/nas rw shared:5 - cifs //ugreen.local/photos rw\n"
    "924 22 0:51 / /mnt/nfs rw shared:6 - nfs4 ugreen.local:/volume1/media rw\n"
    "925 22 0:52 / /run/user/1000/gvfs rw shared:7 - fuse.gvfsd-fuse gvfsd-fuse rw\n"
    "926 22 0:53 / /tmp/slow rw shared:8 - fuse.crow-slowfs crow-slowfs rw\n"
    "927 923 0:54 / /mnt/nas/usb rw shared:9 - ext4 /dev/sdb1 rw\n"
    "928 22 0:55 / /mnt/network/cloud rw shared:10 - davfs https://cloud.example/remote.php/dav rw\n"
    "929 22 0:56 / /mnt/network/box rw shared:11 - fuse.sshfs me@box.lan:/srv rw\n"
    "garbage line without enough fields\n";

const QByteArray kRcloneConf =
    "[gdrive]\n"
    "type = drive\n"
    "client_id = abc.apps.googleusercontent.com\n"
    "token = {\"access_token\":\"never-read-here\"}\n"
    "\n"
    "[gdrive-photos]\n"
    "type = drive\n"
    "\n"
    "[b2]\n"
    "type = b2\n"
    "\n"
    "# a comment\n"
    "[shortcut]\n"
    "type = alias\n"
    "remote = gdrive:Shared\n"
    "\n"
    "[secret]\n"
    "type = crypt\n"
    "remote = gdrive:enc\n"
    "\n"
    "[loop1]\n"
    "type = alias\n"
    "remote = loop2:\n"
    "[loop2]\n"
    "type = alias\n"
    "remote = loop1:\n";

LocationDetector detector()
{
    return LocationDetector::fromText(kMountInfo, kRcloneConf);
}

} // namespace

class TestLocationDetector : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    // Bookmarks like ~/NAS/Plex are shortcuts into the GVfs mount: followed
    // on local disks, never inside a network mount.
    void followsShortcutsOnLocalDisksOnly()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString root = tmp.path();
        const QString gvfs = root + QStringLiteral("/gvfs");
        const QString share = gvfs + QStringLiteral("/smb-share:server=nas,share=plex");
        QVERIFY(QDir().mkpath(share));
        QVERIFY(QDir().mkpath(root + QStringLiteral("/home/NAS")));
        QVERIFY(QDir().mkpath(root + QStringLiteral("/local")));
        QVERIFY(QFile::link(share, root + QStringLiteral("/home/NAS/Plex")));                 // absolute
        QVERIFY(QFile::link(QStringLiteral("NAS/Plex"), root + QStringLiteral("/home/Rel")));  // relative
        QVERIFY(QFile::link(root + QStringLiteral("/local"), share + QStringLiteral("/Trap"))); // inside the share

        const QByteArray mountInfo = "36 35 0:30 / " + QFile::encodeName(root) + " rw - ext4 /dev/sda1 rw\n"
                                     "90 36 0:50 / " + QFile::encodeName(gvfs) + " rw - fuse.gvfsd-fuse gvfsd-fuse rw\n";
        crow::LocationDetector d = crow::LocationDetector::fromText(mountInfo, {});
        QCOMPARE(d.classify(root + QStringLiteral("/home/NAS/Plex/TV")).kind, crow::LocationKind::Local); // off by default
        d.setFollowLinks(true);

        crow::LocationInfo info = d.classify(root + QStringLiteral("/home/NAS/Plex/TV"));
        QCOMPARE(info.kind, crow::LocationKind::Nas);
        QCOMPARE(info.path, share + QStringLiteral("/TV"));
        QCOMPARE(d.classify(root + QStringLiteral("/home/Rel/TV")).path, share + QStringLiteral("/TV"));
        // A shortcut inside the share is not looked at.
        info = d.classify(root + QStringLiteral("/home/NAS/Plex/Trap/x"));
        QCOMPARE(info.kind, crow::LocationKind::Nas);
        QCOMPARE(info.path, share + QStringLiteral("/Trap/x"));
        // Plain local paths are unchanged.
        QCOMPARE(d.classify(root + QStringLiteral("/local/a")).path, root + QStringLiteral("/local/a"));
        QCOMPARE(d.classify(root + QStringLiteral("/local/a")).kind, crow::LocationKind::Local);
    }

    void parsesMountInfo()
    {
        const auto mounts = LocationDetector::parseMountInfo(kMountInfo);
        QCOMPARE(mounts.size(), 14); // the garbage line is skipped
        QCOMPARE(mounts.at(2).fsType, QStringLiteral("fuse.rclone"));
        QCOMPARE(mounts.at(2).source, QStringLiteral("gdrive:"));
        QCOMPARE(mounts.at(3).mountPoint, QStringLiteral("/home/me/Drive Photos"));
    }

    void parsesRcloneTypesAndFollowsAliases()
    {
        const auto types = LocationDetector::parseRcloneTypes(kRcloneConf);
        QCOMPARE(types.value(QStringLiteral("gdrive")), QStringLiteral("drive"));
        QCOMPARE(types.value(QStringLiteral("b2")), QStringLiteral("b2"));
        QCOMPARE(types.value(QStringLiteral("shortcut")), QStringLiteral("drive"));
        QCOMPARE(types.value(QStringLiteral("secret")), QStringLiteral("crypt"));
        // An alias loop must terminate rather than hang.
        QCOMPARE(types.value(QStringLiteral("loop1")), QStringLiteral("alias"));
    }

    void classifies_data()
    {
        QTest::addColumn<QString>("path");
        QTest::addColumn<int>("kind");
        QTest::addColumn<QString>("remote");

        QTest::newRow("root") << "/etc/hosts" << int(LocationKind::Local) << "";
        QTest::newRow("home") << "/home/me/Pictures/a.jpg" << int(LocationKind::Local) << "";
        QTest::newRow("drive mount point") << "/home/me/GoogleDrive" << int(LocationKind::Drive) << "gdrive";
        QTest::newRow("drive file") << "/home/me/GoogleDrive/eBay/x.jpg" << int(LocationKind::Drive) << "gdrive";
        QTest::newRow("prefix is not a parent") << "/home/me/GoogleDriveBackup/x" << int(LocationKind::Local) << "";
        QTest::newRow("escaped space") << "/home/me/Drive Photos/1.jpg" << int(LocationKind::Drive) << "gdrive-photos";
        QTest::newRow("other rclone backend") << "/home/me/Backup/f" << int(LocationKind::Nas) << "b2";
        QTest::newRow("alias of drive") << "/home/me/Aliased/f" << int(LocationKind::Drive) << "shortcut";
        QTest::newRow("crypt over drive") << "/home/me/Secret/f" << int(LocationKind::Nas) << "secret";
        QTest::newRow("cifs") << "/mnt/nas/2024/a.jpg" << int(LocationKind::Nas) << "ugreen.local";
        QTest::newRow("local disk inside nas mount") << "/mnt/nas/usb/a" << int(LocationKind::Local) << "";
        QTest::newRow("nfs") << "/mnt/nfs/film.mkv" << int(LocationKind::Nas) << "ugreen.local";
        QTest::newRow("webdav") << "/mnt/network/cloud/a.txt" << int(LocationKind::Nas) << "cloud.example";
        QTest::newRow("sftp") << "/mnt/network/box/a.txt" << int(LocationKind::Nas) << "box.lan";
        QTest::newRow("gvfs smb") << "/run/user/1000/gvfs/smb-share:server=ugreen.local,share=photos/a.jpg"
                                  << int(LocationKind::Nas) << "ugreen.local";
        QTest::newRow("gvfs mtp") << "/run/user/1000/gvfs/mtp:host=Phone/DCIM" << int(LocationKind::Local) << "Phone";
        QTest::newRow("gvfs google") << "/run/user/1000/gvfs/google-drive:host=gmail.com,user=me/x"
                                     << int(LocationKind::Drive) << "gmail.com";
        QTest::newRow("slowfs") << "/tmp/slow/a.jpg" << int(LocationKind::Nas) << "crow-slowfs";
        QTest::newRow("smb uri") << "smb://ugreen.local/photos/a.jpg" << int(LocationKind::Nas) << "ugreen.local";
        QTest::newRow("sftp uri") << "sftp://box/home" << int(LocationKind::Nas) << "box";
        QTest::newRow("file uri") << "file:///home/me/GoogleDrive/a" << int(LocationKind::Drive) << "gdrive";
        QTest::newRow("trash uri") << "trash:///" << int(LocationKind::Local) << "";
        QTest::newRow("dot-dot") << "/home/me/GoogleDrive/../Pictures" << int(LocationKind::Local) << "";
    }

    void classifies()
    {
        QFETCH(QString, path);
        QFETCH(int, kind);
        QFETCH(QString, remote);
        const crow::LocationInfo info = detector().classify(path);
        QCOMPARE(int(info.kind), kind);
        QCOMPARE(info.remote, remote);
        QVERIFY(!info.description.isEmpty());
    }

    void rcloneRemotePath()
    {
        const auto info = detector().classify(QStringLiteral("/home/me/Drive Photos/1.jpg"));
        QCOMPARE(info.mountPoint, QStringLiteral("/home/me/Drive Photos"));
        QCOMPARE(info.remotePath, QStringLiteral("eBay/Photos"));
    }

    void readsOneRemotesSettings()
    {
        const auto s = LocationDetector::parseRcloneSection(kRcloneConf, QStringLiteral("gdrive"));
        QCOMPARE(s.value(QStringLiteral("type")), QStringLiteral("drive"));
        QCOMPARE(s.value(QStringLiteral("client_id")), QStringLiteral("abc.apps.googleusercontent.com"));
        QVERIFY(s.value(QStringLiteral("token")).startsWith(QLatin1String("{\"access_token\"")));
        QVERIFY(!s.contains(QStringLiteral("remote"))); // that's another section's
        QVERIFY(LocationDetector::parseRcloneSection(kRcloneConf, QStringLiteral("nope")).isEmpty());
    }

    void rcloneDurations()
    {
        QCOMPARE(crow::parseRcloneDuration(QStringLiteral("5m")), 300);
        QCOMPARE(crow::parseRcloneDuration(QStringLiteral("1h30m")), 5400);
        QCOMPARE(crow::parseRcloneDuration(QStringLiteral("45s")), 45);
        QCOMPARE(crow::parseRcloneDuration(QStringLiteral("0")), -1);
        QCOMPARE(crow::parseRcloneDuration(QStringLiteral("0s")), 0);
        QCOMPARE(crow::parseRcloneDuration(QStringLiteral("soon")), -1);
    }

    void mountAdvice()
    {
        const QStringList good { "/usr/bin/rclone", "mount", "gdrive:", "/home/me/GoogleDrive",
                                 "--vfs-cache-mode=full", "--vfs-cache-max-size=5G" };
        QVERIFY(crow::adviseRcloneMount(good).warnings.isEmpty());

        const QStringList bare { "rclone", "mount", "gdrive:", "/home/me/GoogleDrive" };
        const auto a = crow::adviseRcloneMount(bare);
        QCOMPARE(a.warnings.size(), 1);
        QVERIFY(a.warnings[0].contains(QLatin1String("--vfs-cache-mode=full")));

        const QStringList bad { "rclone", "mount", "gdrive:", "/x", "--vfs-cache-mode", "off",
                                "--dir-cache-time", "10s", "--poll-interval=0s" };
        const auto b = crow::adviseRcloneMount(bad);
        QCOMPARE(b.warnings.size(), 3);
        QVERIFY(b.warnings[1].contains(QLatin1String("--dir-cache-time=1h")));
    }

    void unknownRemoteIsNetwork()
    {
        const auto d = LocationDetector::fromText(
            "1 0 0:1 / /x rw - fuse.rclone mystery: rw\n", QByteArray());
        QCOMPARE(int(d.classify(QStringLiteral("/x/y")).kind), int(LocationKind::Nas));
    }

    void emptyTablesMeanLocal()
    {
        const auto d = LocationDetector::fromText(QByteArray(), QByteArray());
        QCOMPARE(int(d.classify(QStringLiteral("/anything")).kind), int(LocationKind::Local));
    }

    // crow-files: fstab automounts (x-systemd.automount): an autofs entry,
    // with the real share on top once opened. The real one counts; before
    // it's opened, fstab says what it will be.
    void automountsCountAsTheirShare()
    {
        const QByteArray mountInfo =
            "22 1 0:30 / / rw - btrfs /dev/nvme0n1p2 rw\n"
            "40 22 0:60 / /mnt/nas/plex rw - autofs systemd-1 rw\n"
            "41 40 0:61 / /mnt/nas/plex rw - cifs //nas.local/plex rw\n"
            "42 22 0:62 / /mnt/network/time\\040machine rw - autofs systemd-1 rw\n"
            "43 22 0:63 / /mnt/local-auto rw - autofs systemd-1 rw\n";
        const QByteArray fstab =
            "UUID=1 / btrfs rw 0 0\n"
            "//nas.local/plex /mnt/nas/plex cifs _netdev,x-systemd.automount 0 0\n"
            "//nas.local/Time\\040Machine  /mnt/network/time\\040machine  cifs  x-systemd.automount  0  0\n"
            "/dev/sdb1 /mnt/local-auto ext4 x-systemd.automount 0 0\n";
        const crow::LocationDetector d = crow::LocationDetector::fromText(mountInfo, {}, fstab);
        crow::LocationInfo plex = d.classify(QStringLiteral("/mnt/nas/plex/film.mkv"));
        QCOMPARE(int(plex.kind), int(LocationKind::Nas));
        QCOMPARE(plex.remote, QStringLiteral("nas.local"));
        crow::LocationInfo tm = d.classify(QStringLiteral("/mnt/network/time machine"));
        QCOMPARE(int(tm.kind), int(LocationKind::Nas));
        QCOMPARE(tm.remote, QStringLiteral("nas.local"));
        QCOMPARE(int(d.classify(QStringLiteral("/mnt/local-auto/x")).kind), int(LocationKind::Local));
        // Without fstab, a not-yet-opened automount is just a folder.
        const crow::LocationDetector bare = crow::LocationDetector::fromText(mountInfo, {});
        QCOMPARE(int(bare.classify(QStringLiteral("/mnt/nas/plex/a")).kind), int(LocationKind::Nas));
        QCOMPARE(int(bare.classify(QStringLiteral("/mnt/network/time machine")).kind), int(LocationKind::Local));
    }
};

QTEST_GUILESS_MAIN(TestLocationDetector)
#include "tst_locationdetector.moc"

