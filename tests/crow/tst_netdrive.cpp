// crow-files: network drives (spec: "Network drives", phase 8). The helper
// runs here as a normal user against a temp folder standing in for /, with
// stand-in systemctl, journalctl, pacman, mount programs, smbclient and
// pkexec: never the real /etc, never a real mount.

#include "NetDrives.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <unistd.h>

using namespace crow::netdrive;

namespace {

const char *kOwnersFstab =
    "# /etc/fstab: static file system information.\n"
    "UUID=1234 / btrfs rw,relatime 0 0\n"
    "\n"
    "//nas.local/plex  /mnt/nas/plex  cifs  credentials=/etc/smbcredentials/nas,uid=1000,_netdev,nofail,x-systemd.automount  0  0\n";

Drive smb()
{
    Drive d;
    d.id = QStringLiteral("nas_photos");
    d.kind = Kind::Smb;
    d.name = QStringLiteral("NAS Photos");
    d.server = QStringLiteral("nas.local");
    d.path = QStringLiteral("Family Photos");
    d.user = QStringLiteral("robin");
    return d;
}

void writeFile(const QString &path, const QByteArray &text, bool executable = false)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write(text);
    f.close();
    if (executable)
        f.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
}

QString readFile(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
}

} // namespace

class TestNetDrive : public QObject
{
    Q_OBJECT

    QTemporaryDir m_tmp;
    QString m_root, m_bin, m_log;

    // Runs a program with the test setup; returns its stdout's last line as JSON.
    QJsonObject runJson(const QString &program, const QStringList &args, const QByteArray &input, int *code = nullptr)
    {
        QProcess p;
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("CROW_NETDRIVE_ROOT"), m_root);
        env.insert(QStringLiteral("CROW_NETDRIVE_SYSTEMCTL"), m_tmp.filePath(QStringLiteral("fake/systemctl")));
        env.insert(QStringLiteral("CROW_NETDRIVE_JOURNALCTL"), m_tmp.filePath(QStringLiteral("fake/journalctl")));
        env.insert(QStringLiteral("CROW_NETDRIVE_PACMAN"), m_tmp.filePath(QStringLiteral("fake/pacman")));
        env.insert(QStringLiteral("CROW_NETDRIVE_BIN_DIR"), m_bin);
        env.insert(QStringLiteral("CROW_NETDRIVE_HOME"), m_tmp.filePath(QStringLiteral("home")));
        env.insert(QStringLiteral("CROW_NETDRIVE_PKEXEC"), m_tmp.filePath(QStringLiteral("fake/pkexec")));
        env.insert(QStringLiteral("CROW_NETDRIVE_HELPER"), QStringLiteral(CROW_NETDRIVE_HELPER_BIN));
        env.insert(QStringLiteral("CROW_SMBCLIENT"), m_tmp.filePath(QStringLiteral("fake/smbclient")));
        env.insert(QStringLiteral("OMANTA_BOOKMARKS_FILE"), m_tmp.filePath(QStringLiteral("bookmarks")));
        env.insert(QStringLiteral("FAKE_LOG"), m_log);
        p.setProcessEnvironment(env);
        p.start(program, args);
        p.write(input);
        p.closeWriteChannel();
        p.waitForFinished(60000);
        if (code)
            *code = p.exitCode();
        const QString all = QString::fromUtf8(p.readAllStandardOutput()).trimmed();
        return QJsonDocument::fromJson(all.section(QLatin1Char('\n'), -1).toUtf8()).object();
    }

    QJsonObject helper(const QJsonObject &request)
    {
        return runJson(QStringLiteral(CROW_NETDRIVE_HELPER_BIN), {}, QJsonDocument(request).toJson());
    }

    static QJsonObject addRequest(const QString &kind, const QString &name, const QString &server, const QString &path,
                                  const QString &user = {}, const QString &password = {})
    {
        return { { QStringLiteral("action"), QStringLiteral("add") },
                 { QStringLiteral("drive"), QJsonObject { { QStringLiteral("kind"), kind }, { QStringLiteral("name"), name },
                                                          { QStringLiteral("server"), server }, { QStringLiteral("path"), path },
                                                          { QStringLiteral("user"), user } } },
                 { QStringLiteral("password"), password } };
    }

    QString fstab() { return readFile(m_root + QStringLiteral("/etc/fstab")); }
    QString log() { return readFile(m_log); }

private Q_SLOTS:
    void initTestCase()
    {
        QVERIFY(m_tmp.isValid());
        m_root = m_tmp.filePath(QStringLiteral("root"));
        m_bin = m_tmp.filePath(QStringLiteral("bin"));
        m_log = m_tmp.filePath(QStringLiteral("calls.log"));
        QDir().mkpath(m_root + QStringLiteral("/etc"));
        QDir().mkpath(m_root + QStringLiteral("/mnt"));
        QDir().mkpath(m_tmp.filePath(QStringLiteral("home/.ssh")));
        writeFile(m_tmp.filePath(QStringLiteral("home/.ssh/id_ed25519")), "key\n");
        writeFile(m_tmp.filePath(QStringLiteral("home/.ssh/known_hosts")), "host\n");
        // systemctl: logs; "start X.mount" fails while FAIL_MOUNT exists; is-active: IN_USE.
        writeFile(m_tmp.filePath(QStringLiteral("fake/systemctl")),
                  "#!/bin/sh\necho \"systemctl $*\" >> \"$FAKE_LOG\"\n"
                  "D=$(dirname \"$0\")\n"
                  "case \"$1 $2\" in\n"
                  "  \"start \"*.mount) [ -e \"$D/FAIL_MOUNT\" ] && { echo \"Job failed\"; exit 1; } ;;\n"
                  "  \"is-active --quiet\") [ -e \"$D/IN_USE\" ] && exit 0; exit 3 ;;\n"
                  "esac\nexit 0\n", true);
        writeFile(m_tmp.filePath(QStringLiteral("fake/journalctl")),
                  "#!/bin/sh\necho \"Mounting /mnt/network/x...\"\necho \"mount error(13): Permission denied\"\n", true);
        // pacman: "installs" the package's mount program into the bin folder.
        writeFile(m_tmp.filePath(QStringLiteral("fake/pacman")),
                  QStringLiteral("#!/bin/sh\necho \"pacman $*\" >> \"$FAKE_LOG\"\n"
                                 "case \"$4\" in nfs-utils) p=mount.nfs ;; sshfs) p=sshfs ;; davfs2) p=mount.davfs ;; *) exit 1 ;; esac\n"
                                 "printf '#!/bin/sh\\n' > \"%1/$p\"; chmod +x \"%1/$p\"\n").arg(m_bin).toUtf8(), true);
        writeFile(m_bin + QStringLiteral("/mount.cifs"), "#!/bin/sh\n", true);
        // pkexec: runs the program as this user (the helper's test mode).
        writeFile(m_tmp.filePath(QStringLiteral("fake/pkexec")), "#!/bin/sh\necho \"pkexec $*\" >> \"$FAKE_LOG\"\nexec \"$@\"\n", true);
        // smbclient: a share list; a wrong password for user "wrong".
        writeFile(m_tmp.filePath(QStringLiteral("fake/smbclient")),
                  "#!/bin/sh\necho \"smbclient $*\" >> \"$FAKE_LOG\"\n"
                  "for a; do case \"$a\" in -A) next=1 ;; *) [ \"$next\" = 1 ] && auth=$a; next= ;; esac; done\n"
                  "[ -n \"$auth\" ] && grep -q 'username = wrong' \"$auth\" && { echo 'session setup failed: NT_STATUS_LOGON_FAILURE'; exit 1; }\n"
                  "if [ \"$1\" = -L ]; then printf 'Disk|Family Photos|\\nDisk|plex|Media\\nDisk|ADMIN$|\\nIPC|IPC$|\\n'; fi\n"
                  "exit 0\n", true);
    }

    void init()
    {
        writeFile(m_root + QStringLiteral("/etc/fstab"), kOwnersFstab);
        QFile::remove(m_log);
        QFile::remove(m_tmp.filePath(QStringLiteral("fake/FAIL_MOUNT")));
        QFile::remove(m_tmp.filePath(QStringLiteral("fake/IN_USE")));
        QDir(m_root + QStringLiteral("/mnt/network")).removeRecursively();
        QDir(m_root + QStringLiteral("/etc/crow-files")).removeRecursively();
        QFile::remove(m_tmp.filePath(QStringLiteral("bookmarks")));
    }

    void idsAndChecks()
    {
        QCOMPARE(makeId(QStringLiteral("NAS Photos"), {}), QStringLiteral("nas_photos"));
        QCOMPARE(makeId(QStringLiteral("NAS Photos"), { QStringLiteral("nas_photos") }), QStringLiteral("nas_photos_2"));
        QCOMPARE(makeId(QStringLiteral("Café – Música!"), {}), QStringLiteral("cafe_musica"));
        QCOMPARE(makeId(QStringLiteral("***"), {}), QStringLiteral("drive"));

        QCOMPARE(problemWith(smb()), QString());
        Drive d = smb();
        d.server = QStringLiteral("nas.local x");
        QVERIFY(!problemWith(d).isEmpty());
        d = smb();
        d.path = QStringLiteral("a/b");
        QVERIFY(!problemWith(d).isEmpty());
        d = smb();
        d.name = QStringLiteral("two\nlines");
        QVERIFY(!problemWith(d).isEmpty());
        d = smb();
        d.user = QStringLiteral("a,b");   // would break into fstab's options
        QVERIFY(!problemWith(d).isEmpty());
        d = smb();
        d.server = QStringLiteral("[fe80::1]");
        QCOMPARE(problemWith(d), QString());
        QVERIFY(!problemWithPassword(Kind::Smb, QStringLiteral("a\nb")).isEmpty());
        QCOMPARE(problemWithPassword(Kind::Smb, QStringLiteral("p@ss word,=\"\\")), QString());

        Drive nfs;
        nfs.id = QStringLiteral("x");
        nfs.name = QStringLiteral("X");
        nfs.kind = Kind::Nfs;
        nfs.server = QStringLiteral("10.0.0.2");
        nfs.path = QStringLiteral("relative");
        QVERIFY(!problemWith(nfs).isEmpty());
        Drive dav;
        dav.id = QStringLiteral("x");
        dav.name = QStringLiteral("X");
        dav.kind = Kind::WebDav;
        dav.server = QStringLiteral("ftp://x");
        dav.user = QStringLiteral("u");
        QVERIFY(!problemWith(dav).isEmpty());
        Drive sftp;
        sftp.id = QStringLiteral("x");
        sftp.name = QStringLiteral("X");
        sftp.kind = Kind::Sftp;
        sftp.server = QStringLiteral("host");
        sftp.user = QStringLiteral("me");
        sftp.identityFile = QStringLiteral("/home/me/.ssh/id,x");
        QVERIFY(!problemWith(sftp).isEmpty());
    }

    void linesAndBlocks()
    {
        const Owner owner { 1000, 1000, QStringLiteral("/home/me") };
        const QString line = fstabLine(smb(), QStringLiteral("/mnt/network/nas_photos"), owner, QStringLiteral("/etc/crow-files/netdrives/nas_photos.cred"));
        QCOMPARE(line, QStringLiteral("//nas.local/Family\\040Photos  /mnt/network/nas_photos  cifs  "
                                      "credentials=/etc/crow-files/netdrives/nas_photos.cred,uid=1000,gid=1000,iocharset=utf8,"
                                      "file_mode=0664,dir_mode=0775,_netdev,nofail,x-systemd.automount,x-systemd.mount-timeout=30  0  0"));
        QCOMPARE(fstabUnescape(QStringLiteral("Family\\040Photos\\134x")), QStringLiteral("Family Photos\\x"));
        QCOMPARE(smbCredentials(smb(), QStringLiteral("s3cret")), QStringLiteral("username=robin\npassword=s3cret\n"));

        Drive sftp;
        sftp.id = QStringLiteral("server");
        sftp.name = QStringLiteral("Server");
        sftp.kind = Kind::Sftp;
        sftp.server = QStringLiteral("box.lan");
        sftp.user = QStringLiteral("me");
        sftp.path = QStringLiteral("/srv/files");
        sftp.port = 2222;
        sftp.identityFile = QStringLiteral("/home/me/.ssh/id_ed25519");
        const QString s = fstabLine(sftp, QStringLiteral("/mnt/network/server"), owner, {});
        QVERIFY(s.startsWith(QStringLiteral("me@box.lan:/srv/files  /mnt/network/server  fuse.sshfs  allow_other,")));
        QVERIFY(s.contains(QStringLiteral("IdentityFile=/home/me/.ssh/id_ed25519,UserKnownHostsFile=/home/me/.ssh/known_hosts,StrictHostKeyChecking=yes")));
        QVERIFY(s.contains(QStringLiteral(",port=2222")));

        Drive dav;
        dav.id = QStringLiteral("cloud");
        dav.name = QStringLiteral("Cloud");
        dav.kind = Kind::WebDav;
        dav.server = QStringLiteral("https://cloud.example/remote.php/dav/files/me/");
        dav.user = QStringLiteral("me");
        QCOMPARE(davfsSecretsBlock(dav, QStringLiteral("/mnt/network/cloud"), QStringLiteral("p\"w\\d")),
                 QStringLiteral("# >>> crow-files network drive cloud\n/mnt/network/cloud \"me\" \"p\\\"w\\\\d\"\n"
                                "# <<< crow-files network drive cloud\n"));

        // Add then remove: the owner's lines come back exactly.
        QString added, error;
        const QString block = fstabBlock(smb(), QStringLiteral("/mnt/network/nas_photos"), owner, QStringLiteral("/c"));
        QVERIFY(withBlock(QString::fromLatin1(kOwnersFstab), QStringLiteral("nas_photos"), block, QStringLiteral("/mnt/network/nas_photos"), &added, &error));
        QVERIFY(added.startsWith(QString::fromLatin1(kOwnersFstab)));
        const QList<Listed> listed = listDrives(added);
        QCOMPARE(listed.size(), 1);
        QCOMPARE(listed.first().name, QStringLiteral("NAS Photos"));
        QCOMPARE(listed.first().source, QStringLiteral("//nas.local/Family Photos"));
        QCOMPARE(listed.first().kind, Kind::Smb);
        bool found = false;
        QCOMPARE(withoutBlock(added, QStringLiteral("nas_photos"), &found), QString::fromLatin1(kOwnersFstab));
        QVERIFY(found);
        // The same id or folder twice: refused.
        QVERIFY(!withBlock(added, QStringLiteral("nas_photos"), block, QStringLiteral("/mnt/network/other"), &added, &error));
        QVERIFY(!withBlock(QString::fromLatin1(kOwnersFstab), QStringLiteral("x"), block, QStringLiteral("/mnt/nas/plex"), &added, &error));
        QVERIFY(error.contains(QStringLiteral("already used")));

        const QList<Listed> others = otherNetworkMounts(QString::fromLatin1(kOwnersFstab));
        QCOMPARE(others.size(), 1);
        QCOMPARE(others.first().mountPoint, QStringLiteral("/mnt/nas/plex"));

        QCOMPARE(unitName(QStringLiteral("/mnt/network/nas_photos")), QStringLiteral("mnt-network-nas_photos"));
        QCOMPARE(unitName(QStringLiteral("/mnt/my-drive")), QStringLiteral("mnt-my\\x2ddrive"));
        const QString escape = QStandardPaths::findExecutable(QStringLiteral("systemd-escape"));
        if (!escape.isEmpty()) {
            QProcess p;
            p.start(escape, { QStringLiteral("--path"), QStringLiteral("/mnt/network/a-b.c_d é") });
            p.waitForFinished();
            QCOMPARE(unitName(QStringLiteral("/mnt/network/a-b.c_d é")), QString::fromUtf8(p.readAllStandardOutput()).trimmed());
        }
    }

    void helperAddsAndRemovesAnSmbDrive()
    {
        const QJsonObject r = helper(addRequest(QStringLiteral("smb"), QStringLiteral("NAS Photos"), QStringLiteral("nas.local"),
                                                QStringLiteral("Family Photos"), QStringLiteral("robin"), QStringLiteral("s3cret")));
        QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(r.value(QStringLiteral("error")).toString()));
        const QString mountPoint = m_root + QStringLiteral("/mnt/network/nas_photos");
        QCOMPARE(r.value(QStringLiteral("mountPoint")).toString(), mountPoint);
        QVERIFY(fstab().startsWith(QString::fromLatin1(kOwnersFstab)));   // the owner's lines untouched
        QVERIFY(fstab().contains(QStringLiteral("//nas.local/Family\\040Photos")));
        QCOMPARE(readFile(m_root + QStringLiteral("/etc/fstab.crow-files.bak")), QString::fromLatin1(kOwnersFstab));
        const QString cred = m_root + QStringLiteral("/etc/crow-files/netdrives/nas_photos.cred");
        QCOMPARE(readFile(cred), QStringLiteral("username=robin\npassword=s3cret\n"));
        // Only the owner (root, in real use) may read the password.
        const QFile::Permissions others = QFile::ReadGroup | QFile::WriteGroup | QFile::ExeGroup | QFile::ReadOther
                                          | QFile::WriteOther | QFile::ExeOther;
        QCOMPARE(QFile::permissions(cred) & others, QFile::Permissions());
        QVERIFY(QFile::permissions(cred) & QFile::ReadOwner);
        QVERIFY(QFileInfo(mountPoint).isDir());
        QVERIFY(log().contains(QStringLiteral("systemctl start ") + unitName(mountPoint) + QStringLiteral(".mount")));
        QVERIFY(!log().contains(QStringLiteral("pacman")));   // cifs-utils already there

        // A second with the same name gets its own id.
        const QJsonObject again = helper(addRequest(QStringLiteral("smb"), QStringLiteral("NAS Photos"), QStringLiteral("nas.local"),
                                                    QStringLiteral("plex"), QStringLiteral("robin"), QStringLiteral("x")));
        QCOMPARE(again.value(QStringLiteral("mountPoint")).toString(), m_root + QStringLiteral("/mnt/network/nas_photos_2"));

        // Removing: in use is refused; otherwise everything goes.
        writeFile(m_tmp.filePath(QStringLiteral("fake/IN_USE")), "");
        QJsonObject gone = helper({ { QStringLiteral("action"), QStringLiteral("remove") }, { QStringLiteral("id"), QStringLiteral("nas_photos") } });
        QVERIFY(!gone.value(QStringLiteral("ok")).toBool());
        QVERIFY(gone.value(QStringLiteral("error")).toString().contains(QStringLiteral("in use")));
        QVERIFY(fstab().contains(QStringLiteral("drive nas_photos\n")) || fstab().contains(QStringLiteral("drive nas_photos ")));
        QFile::remove(m_tmp.filePath(QStringLiteral("fake/IN_USE")));
        gone = helper({ { QStringLiteral("action"), QStringLiteral("remove") }, { QStringLiteral("id"), QStringLiteral("nas_photos") } });
        QVERIFY2(gone.value(QStringLiteral("ok")).toBool(), qPrintable(gone.value(QStringLiteral("error")).toString()));
        gone = helper({ { QStringLiteral("action"), QStringLiteral("remove") }, { QStringLiteral("id"), QStringLiteral("nas_photos_2") } });
        QVERIFY(gone.value(QStringLiteral("ok")).toBool());
        QCOMPARE(fstab(), QString::fromLatin1(kOwnersFstab));
        QVERIFY(!QFile::exists(cred));
        QVERIFY(!QFileInfo::exists(mountPoint));
    }

    void detailsAreReadBack()
    {
        // What the edit dialog is filled in with comes from the fstab block.
        const Owner owner { 1000, 1000, QStringLiteral("/home/me") };
        Drive d = smb();
        d.domain = QStringLiteral("WORKGROUP");
        QList<Listed> listed = listDrives(fstabBlock(d, QStringLiteral("/mnt/network/nas_photos"), owner, QStringLiteral("/c")));
        QCOMPARE(listed.size(), 1);
        QCOMPARE(listed.first().drive.server, QStringLiteral("nas.local"));
        QCOMPARE(listed.first().drive.path, QStringLiteral("Family Photos"));
        QCOMPARE(listed.first().drive.user, QStringLiteral("robin"));
        QCOMPARE(listed.first().drive.domain, QStringLiteral("WORKGROUP"));
        QCOMPARE(listed.first().drive.name, QStringLiteral("NAS Photos"));

        Drive sftp;
        sftp.id = QStringLiteral("box");
        sftp.name = QStringLiteral("Box");
        sftp.kind = Kind::Sftp;
        sftp.server = QStringLiteral("box.lan");
        sftp.user = QStringLiteral("me");
        sftp.path = QStringLiteral("/srv/files");
        sftp.port = 2222;
        sftp.identityFile = QStringLiteral("/home/me/.ssh/id_ed25519");
        listed = listDrives(fstabBlock(sftp, QStringLiteral("/mnt/network/box"), owner, {}));
        QCOMPARE(listed.first().drive.server, QStringLiteral("box.lan"));
        QCOMPARE(listed.first().drive.user, QStringLiteral("me"));
        QCOMPARE(listed.first().drive.path, QStringLiteral("/srv/files"));
        QCOMPARE(listed.first().drive.port, 2222);
        QCOMPARE(listed.first().drive.identityFile, QStringLiteral("/home/me/.ssh/id_ed25519"));

        Drive nfs;
        nfs.id = QStringLiteral("media");
        nfs.name = QStringLiteral("Media");
        nfs.kind = Kind::Nfs;
        nfs.server = QStringLiteral("10.0.0.2");
        nfs.path = QStringLiteral("/volume1/media");
        listed = listDrives(fstabBlock(nfs, QStringLiteral("/mnt/network/media"), owner, {}));
        QCOMPARE(listed.first().drive.server, QStringLiteral("10.0.0.2"));
        QCOMPARE(listed.first().drive.path, QStringLiteral("/volume1/media"));

        // A block from before user names were noted: the rest still reads.
        listed = listDrives(QStringLiteral("# >>> crow-files network drive nas\n# name: Nas\n# kind: smb\n"
                                           "//10.0.0.9/Time\\040Machine  /mnt/network/nas  cifs  credentials=/c  0  0\n"
                                           "# <<< crow-files network drive nas\n"));
        QCOMPARE(listed.first().drive.path, QStringLiteral("Time Machine"));
        QCOMPARE(listed.first().drive.user, QString());

        // The saved passwords, read back to keep them.
        QCOMPARE(smbPassword(smbCredentials(smb(), QStringLiteral("p=w d"))), QStringLiteral("p=w d"));
        Drive dav;
        dav.id = QStringLiteral("cloud");
        dav.kind = Kind::WebDav;
        dav.user = QStringLiteral("me");
        const QString secrets = QStringLiteral("/other \"a\" \"b\"\n")
                                + davfsSecretsBlock(dav, QStringLiteral("/mnt/network/cloud"), QStringLiteral("p\"w\\d x"));
        QCOMPARE(davfsPassword(secrets, QStringLiteral("cloud")), QStringLiteral("p\"w\\d x"));
        QCOMPARE(davfsPassword(secrets, QStringLiteral("nope")), QString());
    }

    void networkFolderIsOpenToEveryone()
    {
        // The drives' folders must be reachable by their owner, not only root.
        const QJsonObject r = helper(addRequest(QStringLiteral("smb"), QStringLiteral("NAS Photos"), QStringLiteral("nas.local"),
                                                QStringLiteral("photos"), QStringLiteral("robin"), QStringLiteral("s3cret")));
        QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(r.value(QStringLiteral("error")).toString()));
        const QString network = m_root + QStringLiteral("/mnt/network");
        const QFile::Permissions open = QFile::ReadOther | QFile::ExeOther | QFile::ReadGroup | QFile::ExeGroup;
        QCOMPARE(QFile::permissions(network) & open, open);
        QCOMPARE(QFile::permissions(network + QStringLiteral("/nas_photos")) & open, open);

        // One made private by the first version is mended by any request.
        QFile::setPermissions(network, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        helper({ { QStringLiteral("action"), QStringLiteral("remove") }, { QStringLiteral("id"), QStringLiteral("nothing") } });
        QCOMPARE(QFile::permissions(network) & open, open);
    }

    void helperChangesADriveInPlace()
    {
        QJsonObject r = helper(addRequest(QStringLiteral("smb"), QStringLiteral("NAS Photos"), QStringLiteral("nas.local"),
                                          QStringLiteral("Family Photos"), QStringLiteral("robin"), QStringLiteral("s3cret")));
        QVERIFY(r.value(QStringLiteral("ok")).toBool());
        const QString mountPoint = r.value(QStringLiteral("mountPoint")).toString();
        const QString cred = m_root + QStringLiteral("/etc/crow-files/netdrives/nas_photos.cred");

        // New name and share, no password: the saved one is kept, the folder too.
        QJsonObject edit = addRequest(QStringLiteral("smb"), QStringLiteral("Plex"), QStringLiteral("nas.local"),
                                      QStringLiteral("plex"), QStringLiteral("robin2"));
        edit.insert(QStringLiteral("action"), QStringLiteral("edit"));
        edit.insert(QStringLiteral("id"), QStringLiteral("nas_photos"));
        edit.insert(QStringLiteral("keepPassword"), true);
        QFile::remove(m_log);
        r = helper(edit);
        QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(r.value(QStringLiteral("error")).toString()));
        QCOMPARE(r.value(QStringLiteral("mountPoint")).toString(), mountPoint);
        QCOMPARE(readFile(cred), QStringLiteral("username=robin2\npassword=s3cret\n"));
        QList<Listed> listed = listDrives(fstab());
        QCOMPARE(listed.size(), 1);
        QCOMPARE(listed.first().name, QStringLiteral("Plex"));
        QCOMPARE(listed.first().source, QStringLiteral("//nas.local/plex"));
        QCOMPARE(listed.first().drive.user, QStringLiteral("robin2"));
        QVERIFY(fstab().startsWith(QString::fromLatin1(kOwnersFstab)));
        QVERIFY(log().contains(QStringLiteral("systemctl stop ") + unitName(mountPoint)));
        QVERIFY(log().contains(QStringLiteral("systemctl start ") + unitName(mountPoint) + QStringLiteral(".mount")));

        // A change that doesn't connect leaves the drive exactly as it was.
        const QString before = fstab();
        writeFile(m_tmp.filePath(QStringLiteral("fake/FAIL_MOUNT")), "");
        edit.insert(QStringLiteral("keepPassword"), false);
        edit.insert(QStringLiteral("password"), QStringLiteral("new"));
        r = helper(edit);
        QVERIFY(!r.value(QStringLiteral("ok")).toBool());
        QVERIFY2(r.value(QStringLiteral("error")).toString().contains(QStringLiteral("left as it was")),
                 qPrintable(r.value(QStringLiteral("error")).toString()));
        QCOMPARE(fstab(), before);
        QCOMPARE(readFile(cred), QStringLiteral("username=robin2\npassword=s3cret\n"));
        QFile::remove(m_tmp.filePath(QStringLiteral("fake/FAIL_MOUNT")));

        // In use: refused, nothing changed. An unknown id: refused.
        writeFile(m_tmp.filePath(QStringLiteral("fake/IN_USE")), "");
        r = helper(edit);
        QVERIFY(r.value(QStringLiteral("error")).toString().contains(QStringLiteral("in use")));
        QCOMPARE(fstab(), before);
        QFile::remove(m_tmp.filePath(QStringLiteral("fake/IN_USE")));
        edit.insert(QStringLiteral("id"), QStringLiteral("nothing"));
        r = helper(edit);
        QVERIFY(!r.value(QStringLiteral("ok")).toBool());
        QCOMPARE(fstab(), before);
    }

    void helperTakesOutADriveThatDoesntConnect()
    {
        writeFile(m_tmp.filePath(QStringLiteral("fake/FAIL_MOUNT")), "");
        const QJsonObject r = helper(addRequest(QStringLiteral("smb"), QStringLiteral("NAS Photos"), QStringLiteral("nas.local"),
                                                QStringLiteral("photos"), QStringLiteral("robin"), QStringLiteral("wrong")));
        QVERIFY(!r.value(QStringLiteral("ok")).toBool());
        QVERIFY2(r.value(QStringLiteral("error")).toString().contains(QStringLiteral("user name or password")),
                 qPrintable(r.value(QStringLiteral("error")).toString()));
        QVERIFY(r.value(QStringLiteral("error")).toString().contains(QStringLiteral("Nothing was added")));
        QCOMPARE(fstab(), QString::fromLatin1(kOwnersFstab));
        QVERIFY(!QFile::exists(m_root + QStringLiteral("/etc/crow-files/netdrives/nas_photos.cred")));
        QVERIFY(!QFileInfo::exists(m_root + QStringLiteral("/mnt/network/nas_photos")));
    }

    void helperInstallsWhatAKindNeeds()
    {
        QFile::remove(m_bin + QStringLiteral("/mount.nfs"));
        const QJsonObject r = helper(addRequest(QStringLiteral("nfs"), QStringLiteral("Media"), QStringLiteral("10.0.0.2"),
                                                QStringLiteral("/volume1/media")));
        QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(r.value(QStringLiteral("error")).toString()));
        QVERIFY(log().contains(QStringLiteral("pacman -S --needed --noconfirm nfs-utils")));
        QVERIFY(fstab().contains(QStringLiteral("10.0.0.2:/volume1/media  ") + m_root + QStringLiteral("/mnt/network/media  nfs  soft,timeo=100,")));
        QVERIFY(!QFile::exists(m_root + QStringLiteral("/etc/crow-files/netdrives/media.cred")));   // NFS has no sign-in
    }

    void helperRefusesBadRequests()
    {
        // A line break smuggled into a field, an unknown kind, an SFTP key from outside .ssh.
        QJsonObject r = helper(addRequest(QStringLiteral("smb"), QStringLiteral("X"), QStringLiteral("nas.local"),
                                          QStringLiteral("share"), QStringLiteral("robin"), QStringLiteral("a\nUUID=evil / ext4")));
        QVERIFY(!r.value(QStringLiteral("ok")).toBool());
        r = helper(addRequest(QStringLiteral("smb"), QStringLiteral("X"), QStringLiteral("nas.local\n/dev/sda1 /boot ext4"),
                              QStringLiteral("share"), QStringLiteral("robin"), QStringLiteral("p")));
        QVERIFY(!r.value(QStringLiteral("ok")).toBool());
        r = helper(addRequest(QStringLiteral("ext4"), QStringLiteral("X"), QStringLiteral("x"), QStringLiteral("/")));
        QVERIFY(!r.value(QStringLiteral("ok")).toBool());
        QJsonObject sftp = addRequest(QStringLiteral("sftp"), QStringLiteral("Box"), QStringLiteral("box.lan"), {}, QStringLiteral("me"));
        QJsonObject drive = sftp.value(QStringLiteral("drive")).toObject();
        drive.insert(QStringLiteral("identityFile"), m_tmp.filePath(QStringLiteral("bookmarks")));
        sftp.insert(QStringLiteral("drive"), drive);
        r = helper(sftp);
        QVERIFY(r.value(QStringLiteral("error")).toString().contains(QStringLiteral(".ssh")));
        r = helper({ { QStringLiteral("action"), QStringLiteral("remove") }, { QStringLiteral("id"), QStringLiteral("../../etc") } });
        QVERIFY(!r.value(QStringLiteral("ok")).toBool());
        QCOMPARE(fstab(), QString::fromLatin1(kOwnersFstab));
    }

    void commandChecksFirstThenAddsWithBookmark()
    {
        const QString cli = QStringLiteral(CROW_NETDRIVE_BIN);
        // A wrong password is caught before any admin password is asked for.
        QJsonObject request = addRequest(QStringLiteral("smb"), QStringLiteral("NAS Photos"), QStringLiteral("nas.local"),
                                         QStringLiteral("photos"), QStringLiteral("wrong"), QStringLiteral("x"));
        QJsonObject r = runJson(cli, { QStringLiteral("add"), QStringLiteral("--json") }, QJsonDocument(request).toJson());
        QVERIFY(!r.value(QStringLiteral("ok")).toBool());
        QVERIFY(r.value(QStringLiteral("error")).toString().contains(QStringLiteral("user name or password")));
        QVERIFY(!log().contains(QStringLiteral("pkexec")));

        request = addRequest(QStringLiteral("smb"), QStringLiteral("NAS Photos"), QStringLiteral("nas.local"),
                             QStringLiteral("photos"), QStringLiteral("robin"), QStringLiteral("s3cret"));
        r = runJson(cli, { QStringLiteral("add"), QStringLiteral("--json") }, QJsonDocument(request).toJson());
        QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(r.value(QStringLiteral("error")).toString()));
        QVERIFY(log().contains(QStringLiteral("pkexec ")));
        const QString mountPoint = r.value(QStringLiteral("mountPoint")).toString();
        QVERIFY(readFile(m_tmp.filePath(QStringLiteral("bookmarks"))).contains(QStringLiteral("file://") + mountPoint + QStringLiteral(" NAS Photos")));

        QJsonObject list = runJson(cli, { QStringLiteral("list"), QStringLiteral("--json") }, {});
        QCOMPARE(list.value(QStringLiteral("drives")).toArray().size(), 1);
        QCOMPARE(list.value(QStringLiteral("others")).toArray().size(), 1);   // the owner's own Plex line

        // The drive's details come with the list, to change it.
        const QJsonObject listedDrive = list.value(QStringLiteral("drives")).toArray().first().toObject().value(QStringLiteral("drive")).toObject();
        QCOMPARE(listedDrive.value(QStringLiteral("path")).toString(), QStringLiteral("photos"));
        QCOMPARE(listedDrive.value(QStringLiteral("user")).toString(), QStringLiteral("robin"));

        // Changing it without a password: no sign-in check (only root can
        // read the saved one); the bookmark takes the new name.
        QFile::remove(m_log);
        request = addRequest(QStringLiteral("smb"), QStringLiteral("Holiday Photos"), QStringLiteral("nas.local"),
                             QStringLiteral("photos"), QStringLiteral("robin"));
        r = runJson(cli, { QStringLiteral("edit"), QStringLiteral("nas_photos"), QStringLiteral("--json") }, QJsonDocument(request).toJson());
        QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(r.value(QStringLiteral("error")).toString()));
        QVERIFY(!log().contains(QStringLiteral("smbclient")));
        QCOMPARE(r.value(QStringLiteral("mountPoint")).toString(), mountPoint);
        const QString bookmarks = readFile(m_tmp.filePath(QStringLiteral("bookmarks")));
        QVERIFY(bookmarks.contains(QStringLiteral("file://") + mountPoint + QStringLiteral(" Holiday Photos")));
        QVERIFY(!bookmarks.contains(QStringLiteral(" NAS Photos")));
        QCOMPARE(readFile(m_root + QStringLiteral("/etc/crow-files/netdrives/nas_photos.cred")),
                 QStringLiteral("username=robin\npassword=s3cret\n"));
        // With a new password, the sign-in is checked first.
        request = addRequest(QStringLiteral("smb"), QStringLiteral("Holiday Photos"), QStringLiteral("nas.local"),
                             QStringLiteral("photos"), QStringLiteral("wrong"), QStringLiteral("x"));
        r = runJson(cli, { QStringLiteral("edit"), QStringLiteral("nas_photos"), QStringLiteral("--json") }, QJsonDocument(request).toJson());
        QVERIFY(r.value(QStringLiteral("error")).toString().contains(QStringLiteral("user name or password")));

        r = runJson(cli, { QStringLiteral("remove"), QStringLiteral("nas_photos"), QStringLiteral("--json") }, {});
        QVERIFY(r.value(QStringLiteral("ok")).toBool());
        QVERIFY(!readFile(m_tmp.filePath(QStringLiteral("bookmarks"))).contains(mountPoint));
        QCOMPARE(fstab(), QString::fromLatin1(kOwnersFstab));
    }

    void sharesAreListed()
    {
        const QJsonObject r = runJson(QStringLiteral(CROW_NETDRIVE_BIN), { QStringLiteral("shares"), QStringLiteral("nas.local"), QStringLiteral("--json") }, {});
        QVERIFY(r.value(QStringLiteral("ok")).toBool());
        QCOMPARE(r.value(QStringLiteral("shares")).toVariant().toStringList(), (QStringList { QStringLiteral("Family Photos"), QStringLiteral("plex") }));
    }
};

QTEST_GUILESS_MAIN(TestNetDrive)
#include "tst_netdrive.moc"
