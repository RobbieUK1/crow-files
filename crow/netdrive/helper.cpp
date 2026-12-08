// crow-netdrive-helper: the only part of Crow Files that runs as root
// (spec: "Network drives"). Started by `crow-netdrive` through pkexec, one
// request as JSON on stdin, one answer as JSON on stdout:
//
//   {"action":"add", "drive":{kind,name,server,path,user,domain,port,identityFile}, "password":"…"}
//   {"action":"edit", "id":"…", "drive":{…}, "password":"…", "keepPassword":true}
//   {"action":"remove", "id":"…"}
//
// It writes only its own marked blocks in /etc/fstab and /etc/davfs2/secrets,
// /etc/crow-files/netdrives/ID.cred and the folder /mnt/network/ID, installs
// the package a drive type needs, and starts the mount; a drive that doesn't
// connect is taken out again. Whose drive it is comes from PKEXEC_UID only.
//
// Tests: run as a normal user with CROW_NETDRIVE_ROOT (a temp folder standing
// in for /) and stand-in programs; those settings are ignored when root.

#include "NetDrives.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSaveFile>
#include <QTextStream>

#include <cstdio>
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace crow::netdrive;

namespace {

struct Setup
{
    bool testing = false;
    QString root;        // "" for the real /
    QString systemctl = QStringLiteral("/usr/bin/systemctl");
    QString journalctl = QStringLiteral("/usr/bin/journalctl");
    QString pacman = QStringLiteral("/usr/bin/pacman");
    QStringList binDirs { QStringLiteral("/usr/bin"), QStringLiteral("/usr/sbin"), QStringLiteral("/bin"),
                          QStringLiteral("/sbin") };
    Owner owner;
    QString path(const QString &absolute) const { return root + absolute; }
};

void answer(const QJsonObject &o)
{
    std::fputs(QJsonDocument(o).toJson(QJsonDocument::Compact).constData(), stdout);
    std::fputc('\n', stdout);
}

int fail(const QString &message)
{
    answer({ { QStringLiteral("ok"), false }, { QStringLiteral("error"), message } });
    return 1;
}

bool run(const QString &program, const QStringList &args, int timeoutMs, QString *output = nullptr)
{
    QProcess p;
    p.setProcessChannelMode(QProcess::MergedChannels);
    p.start(program, args);
    if (!p.waitForStarted(5000))
        return false;
    p.closeWriteChannel();
    if (!p.waitForFinished(timeoutMs)) {
        p.kill();
        p.waitForFinished(2000);
        if (output)
            *output = QStringLiteral("took too long");
        return false;
    }
    if (output)
        *output = QString::fromUtf8(p.readAll()).trimmed();
    return p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
}

bool readFile(const QString &path, QString *text)
{
    QFile f(path);
    if (!f.exists()) {
        text->clear();
        return true;
    }
    if (!f.open(QIODevice::ReadOnly))
        return false;
    *text = QString::fromUtf8(f.readAll());
    return true;
}

bool writeFile(const QString &path, const QString &text, QFile::Permissions permissions)
{
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly))
        return false;
    f.write(text.toUtf8());
    if (!f.commit())
        return false;
    return QFile::setPermissions(path, permissions);
}

const QFile::Permissions kPrivate = QFile::ReadOwner | QFile::WriteOwner;
const QFile::Permissions kPublic = QFile::ReadOwner | QFile::WriteOwner | QFile::ReadGroup | QFile::ReadOther;

bool haveProgram(const Setup &s, const QString &name)
{
    for (const QString &dir : s.binDirs)
        if (QFileInfo(dir + QLatin1Char('/') + name).isExecutable())
            return true;
    return false;
}

QString whyNotMounted(const Setup &s, const QString &unit, const QString &systemctlSaid)
{
    QString log;
    run(s.journalctl, { QStringLiteral("-b"), QStringLiteral("-u"), unit + QStringLiteral(".mount"), QStringLiteral("-n"),
                        QStringLiteral("6"), QStringLiteral("-o"), QStringLiteral("cat"), QStringLiteral("--no-pager") },
        10000, &log);
    // The lines that say something: mount's own errors.
    QStringList useful;
    for (const QString &line : log.split(QLatin1Char('\n'))) {
        const QString l = line.trimmed();
        if (l.isEmpty() || l.startsWith(QLatin1String("Mounting ")) || l.startsWith(QLatin1String("Failed to mount"))
            || l.contains(QLatin1String("Mount process exited")) || l.contains(QLatin1String("Failed with result")))
            continue;
        useful << l;
    }
    const QString text = useful.isEmpty() ? systemctlSaid : useful.join(QStringLiteral("; "));
    if (text.contains(QLatin1String("error(13)")) || text.contains(QLatin1String("Permission denied")))
        return QStringLiteral("the server refused the user name or password (%1)").arg(text);
    if (text.contains(QLatin1String("error(2)")) || text.contains(QLatin1String("No such file")))
        return QStringLiteral("the server has no such share or folder (%1)").arg(text);
    if (text.contains(QLatin1String("Host is down")) || text.contains(QLatin1String("No route"))
        || text.contains(QLatin1String("could not resolve")) || text.contains(QLatin1String("timed out")))
        return QStringLiteral("the server couldn't be reached (%1)").arg(text);
    return text.isEmpty() ? QStringLiteral("it didn't connect") : text;
}

const QFile::Permissions kOpenFolder = kPublic | QFile::ExeOwner | QFile::ExeGroup | QFile::ExeOther;

// /mnt/network: everyone must be able to go in (the umask here makes new
// folders private), or the drives inside can't be opened by their owner.
bool openMountRoot(const Setup &s, bool make)
{
    const QString root = s.path(QStringLiteral("/mnt/network"));
    if (!QFileInfo::exists(root) && (!make || !QDir().mkpath(root)))
        return false;
    return QFile::setPermissions(root, kOpenFolder);
}

// What a drive needs before it's written: its SSH key checked, the program
// that mounts it installed. "" when ready.
QString prepare(const Setup &s, const Drive &d)
{
    if (d.kind == Kind::Sftp) {
        // The key must be the owner's own, in their .ssh folder.
        const QString ssh = QDir(s.owner.home + QStringLiteral("/.ssh")).canonicalPath();
        const QFileInfo key(d.identityFile);
        if (ssh.isEmpty() || !key.isFile() || !key.canonicalFilePath().startsWith(ssh + QLatin1Char('/')))
            return QStringLiteral("choose an SSH key from your .ssh folder");
        if (!QFileInfo::exists(ssh + QStringLiteral("/known_hosts")))
            return QStringLiteral("connect to the server once with ssh first, so its key is known");
    }
    if (!haveProgram(s, mountProgram(d.kind))) {
        QString said;
        if (!run(s.pacman, { QStringLiteral("-S"), QStringLiteral("--needed"), QStringLiteral("--noconfirm"), package(d.kind) },
                 600000, &said)
            || !haveProgram(s, mountProgram(d.kind)))
            return QStringLiteral("couldn't install %1 (%2)").arg(package(d.kind), said.section(QLatin1Char('\n'), -1));
    }
    return {};
}

// Stops a drive's mount (to change or remove it); false when it's in use.
bool stopDrive(const Setup &s, const QString &unit)
{
    run(s.systemctl, { QStringLiteral("stop"), unit + QStringLiteral(".automount"), unit + QStringLiteral(".mount") }, 60000);
    if (run(s.systemctl, { QStringLiteral("is-active"), QStringLiteral("--quiet"), unit + QStringLiteral(".mount") }, 10000)) {
        run(s.systemctl, { QStringLiteral("start"), unit + QStringLiteral(".automount") }, 30000);
        return false;
    }
    return true;
}

// Starts a drive's mount now; "" when it connected, else why not.
QString startDrive(const Setup &s, const QString &unit)
{
    QString said;
    run(s.systemctl, { QStringLiteral("daemon-reload") }, 30000);
    run(s.systemctl, { QStringLiteral("start"), unit + QStringLiteral(".automount") }, 30000, &said);
    if (run(s.systemctl, { QStringLiteral("start"), unit + QStringLiteral(".mount") }, 60000, &said))
        return {};
    return whyNotMounted(s, unit, said);
}

bool backUpFstab(const QString &fstabPath)
{
    if (!QFile::exists(fstabPath))
        return true;
    QFile::remove(fstabPath + QStringLiteral(".crow-files.bak"));
    return QFile::copy(fstabPath, fstabPath + QStringLiteral(".crow-files.bak"));
}

struct Written
{
    QString fstab;           // the file as it was
    QString credentials;     // written, to remove
    QString secretsPath;
    QString secrets;         // as it was, when changed
    bool secretsChanged = false;
    QString mountPoint;
    bool madeMountPoint = false;
};

void undo(const Setup &s, const Written &w, const QString &unit)
{
    run(s.systemctl, { QStringLiteral("stop"), unit + QStringLiteral(".automount"), unit + QStringLiteral(".mount") }, 30000);
    writeFile(s.path(QStringLiteral("/etc/fstab")), w.fstab, kPublic);
    if (!w.credentials.isEmpty())
        QFile::remove(w.credentials);
    if (w.secretsChanged)
        writeFile(w.secretsPath, w.secrets, kPrivate);
    if (w.madeMountPoint)
        QDir().rmdir(w.mountPoint);
    run(s.systemctl, { QStringLiteral("daemon-reload") }, 30000);
}

int add(const Setup &s, const QJsonObject &request)
{
    bool known = false;
    Drive d = driveFromJson(request.value(QLatin1String("drive")).toObject(), &known);
    if (!known)
        return fail(QStringLiteral("unknown kind of drive"));
    const QString password = request.value(QLatin1String("password")).toString();

    const QString fstabPath = s.path(QStringLiteral("/etc/fstab"));
    Written w;
    if (!readFile(fstabPath, &w.fstab))
        return fail(QStringLiteral("couldn't read /etc/fstab"));
    QStringList taken;
    for (const Listed &l : listDrives(w.fstab))
        taken << l.id;
    const QString mountRoot = s.path(QStringLiteral("/mnt/network"));
    taken += QDir(mountRoot).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden);
    d.id = makeId(d.name, taken);

    if (const QString problem = problemWith(d); !problem.isEmpty())
        return fail(problem);
    if (const QString problem = problemWithPassword(d.kind, password); !problem.isEmpty())
        return fail(problem);

    if (const QString problem = prepare(s, d); !problem.isEmpty())
        return fail(problem);

    w.mountPoint = mountRoot + QLatin1Char('/') + d.id;
    const QString unit = unitName(w.mountPoint);
    QString credentials;
    if (d.kind == Kind::Smb)
        credentials = s.path(QStringLiteral("/etc/crow-files/netdrives/")) + d.id + QStringLiteral(".cred");
    QString newFstab, error;
    if (!withBlock(w.fstab, d.id, fstabBlock(d, w.mountPoint, s.owner, credentials), w.mountPoint, &newFstab, &error))
        return fail(error);

    // Write: a copy of fstab first, then the sign-in, the folder, fstab.
    if (!backUpFstab(fstabPath))
        return fail(QStringLiteral("couldn't keep a copy of /etc/fstab, so nothing was changed"));
    if (!credentials.isEmpty()) {
        const QString dir = QFileInfo(credentials).absolutePath();
        if (!QDir().mkpath(dir) || !QFile::setPermissions(dir, kPrivate | QFile::ExeOwner)
            || !writeFile(credentials, smbCredentials(d, password), kPrivate)) {
            QFile::remove(credentials);
            return fail(QStringLiteral("couldn't save the sign-in, so nothing was changed"));
        }
        w.credentials = credentials;
    }
    if (d.kind == Kind::WebDav) {
        w.secretsPath = s.path(QStringLiteral("/etc/davfs2/secrets"));
        readFile(w.secretsPath, &w.secrets);
        QString newSecrets;
        if (!withBlock(w.secrets, d.id, davfsSecretsBlock(d, w.mountPoint, password), QStringLiteral("\x01"), &newSecrets, &error)
            || !QDir().mkpath(QFileInfo(w.secretsPath).absolutePath()) || !writeFile(w.secretsPath, newSecrets, kPrivate)) {
            undo(s, w, unit);
            return fail(QStringLiteral("couldn't save the sign-in, so nothing was changed"));
        }
        w.secretsChanged = true;
    }
    if (!QFileInfo::exists(w.mountPoint)) {
        if (!openMountRoot(s, true) || !QDir().mkpath(w.mountPoint)) {
            undo(s, w, unit);
            return fail(QStringLiteral("couldn't make %1").arg(w.mountPoint));
        }
        QFile::setPermissions(w.mountPoint, kOpenFolder);
        w.madeMountPoint = true;
    } else if (!QDir(w.mountPoint).isEmpty(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden)) {
        undo(s, w, unit);
        return fail(QStringLiteral("%1 isn't empty").arg(w.mountPoint));
    }
    if (!writeFile(fstabPath, newFstab, kPublic)) {
        undo(s, w, unit);
        return fail(QStringLiteral("couldn't write /etc/fstab, so nothing was changed"));
    }

    // Connect now: a drive that doesn't is taken out again.
    if (const QString why = startDrive(s, unit); !why.isEmpty()) {
        undo(s, w, unit);
        return fail(QStringLiteral("Couldn't connect: %1. Nothing was added.").arg(why));
    }
    answer({ { QStringLiteral("ok"), true }, { QStringLiteral("id"), d.id }, { QStringLiteral("name"), d.name },
             { QStringLiteral("mountPoint"), w.mountPoint } });
    return 0;
}

// Changes a drive in place: same id, same folder (so whatever uses the
// folder, Plex say, keeps working). An empty password keeps the one saved.
// A drive that doesn't connect after the change is put back as it was.
int edit(const Setup &s, const QJsonObject &request)
{
    const QString id = request.value(QLatin1String("id")).toString();
    bool known = false;
    Drive d = driveFromJson(request.value(QLatin1String("drive")).toObject(), &known);
    if (!known)
        return fail(QStringLiteral("unknown kind of drive"));
    d.id = id;
    if (const QString problem = problemWith(d); !problem.isEmpty())
        return fail(problem);
    const bool keepPassword = request.value(QLatin1String("keepPassword")).toBool();
    QString password = request.value(QLatin1String("password")).toString();
    if (!keepPassword)
        if (const QString problem = problemWithPassword(d.kind, password); !problem.isEmpty())
            return fail(problem);

    const QString fstabPath = s.path(QStringLiteral("/etc/fstab"));
    QString fstab;
    if (!readFile(fstabPath, &fstab))
        return fail(QStringLiteral("couldn't read /etc/fstab"));
    Listed old;
    for (const Listed &l : listDrives(fstab))
        if (l.id == id)
            old = l;
    if (old.mountPoint.isEmpty())
        return fail(QStringLiteral("there's no drive %1 in /etc/fstab").arg(id));
    const QString mountPoint = old.mountPoint;
    const QString unit = unitName(mountPoint);

    // The sign-in as it is now (to keep its password, and to put it back).
    const QString credentials = s.path(QStringLiteral("/etc/crow-files/netdrives/")) + id + QStringLiteral(".cred");
    const QString secretsPath = s.path(QStringLiteral("/etc/davfs2/secrets"));
    QString oldCredentials, oldSecrets;
    readFile(credentials, &oldCredentials);
    readFile(secretsPath, &oldSecrets);
    if (keepPassword && (d.kind == Kind::Smb || d.kind == Kind::WebDav)) {
        const bool had = old.kind == d.kind
                         && (d.kind == Kind::Smb ? oldCredentials.contains(QLatin1String("password="))
                                                 : oldSecrets.contains(blockBegin(id) + QLatin1Char('\n')));
        if (!had)
            return fail(QStringLiteral("type the password: there's none saved for this kind of drive"));
        password = d.kind == Kind::Smb ? smbPassword(oldCredentials) : davfsPassword(oldSecrets, id);
    }

    if (const QString problem = prepare(s, d); !problem.isEmpty())
        return fail(problem);

    QString newFstab, error;
    if (!withBlock(withoutBlock(fstab, id), id, fstabBlock(d, mountPoint, s.owner, d.kind == Kind::Smb ? credentials : QString()),
                   mountPoint, &newFstab, &error))
        return fail(error);
    bool inSecrets = false;
    QString newSecrets = withoutBlock(oldSecrets, id, &inSecrets);
    if (d.kind == Kind::WebDav
        && !withBlock(newSecrets, id, davfsSecretsBlock(d, mountPoint, password), QStringLiteral("\x01"), &newSecrets, &error))
        return fail(error);
    const bool secretsChange = inSecrets || d.kind == Kind::WebDav;

    if (!stopDrive(s, unit))
        return fail(QStringLiteral("the drive is in use (close any window or terminal using it), so it wasn't changed"));
    openMountRoot(s, true);

    // Puts everything back as it was, connected again the old way.
    const auto putBack = [&] {
        run(s.systemctl, { QStringLiteral("stop"), unit + QStringLiteral(".automount"), unit + QStringLiteral(".mount") }, 30000);
        writeFile(fstabPath, fstab, kPublic);
        if (oldCredentials.isEmpty())
            QFile::remove(credentials);
        else
            writeFile(credentials, oldCredentials, kPrivate);
        if (secretsChange)
            writeFile(secretsPath, oldSecrets, kPrivate);
        run(s.systemctl, { QStringLiteral("daemon-reload") }, 30000);
        run(s.systemctl, { QStringLiteral("start"), unit + QStringLiteral(".automount") }, 30000);
    };

    if (!backUpFstab(fstabPath)) {
        putBack();
        return fail(QStringLiteral("couldn't keep a copy of /etc/fstab, so nothing was changed"));
    }
    bool written = true;
    if (d.kind == Kind::Smb) {
        const QString dir = QFileInfo(credentials).absolutePath();
        written = QDir().mkpath(dir) && QFile::setPermissions(dir, kPrivate | QFile::ExeOwner)
                  && writeFile(credentials, smbCredentials(d, password), kPrivate);
    } else {
        QFile::remove(credentials);
    }
    if (written && secretsChange)
        written = QDir().mkpath(QFileInfo(secretsPath).absolutePath()) && writeFile(secretsPath, newSecrets, kPrivate);
    if (written)
        written = writeFile(fstabPath, newFstab, kPublic);
    if (!written) {
        putBack();
        return fail(QStringLiteral("couldn't save the change, so the drive was left as it was"));
    }

    if (const QString why = startDrive(s, unit); !why.isEmpty()) {
        putBack();
        return fail(QStringLiteral("Couldn't connect: %1. The drive was left as it was.").arg(why));
    }
    answer({ { QStringLiteral("ok"), true }, { QStringLiteral("id"), id }, { QStringLiteral("name"), d.name },
             { QStringLiteral("mountPoint"), mountPoint } });
    return 0;
}

int remove(const Setup &s, const QJsonObject &request)
{
    const QString id = request.value(QLatin1String("id")).toString();
    Drive probe;
    probe.id = id;
    probe.name = QStringLiteral("x");
    probe.server = QStringLiteral("x");
    probe.path = QStringLiteral("/x");
    probe.kind = Kind::Nfs;
    if (!problemWith(probe).isEmpty())
        return fail(QStringLiteral("unknown drive"));

    const QString fstabPath = s.path(QStringLiteral("/etc/fstab"));
    QString fstab;
    if (!readFile(fstabPath, &fstab))
        return fail(QStringLiteral("couldn't read /etc/fstab"));
    QString mountPoint;
    for (const Listed &l : listDrives(fstab))
        if (l.id == id)
            mountPoint = l.mountPoint;
    if (mountPoint.isEmpty())
        return fail(QStringLiteral("there's no drive %1 in /etc/fstab").arg(id));
    const QString unit = unitName(mountPoint);

    if (!stopDrive(s, unit))
        return fail(QStringLiteral("the drive is in use (close any window or terminal using it), so it wasn't removed"));

    backUpFstab(fstabPath);
    if (!writeFile(fstabPath, withoutBlock(fstab, id), kPublic))
        return fail(QStringLiteral("couldn't write /etc/fstab"));
    QFile::remove(s.path(QStringLiteral("/etc/crow-files/netdrives/")) + id + QStringLiteral(".cred"));
    const QString secretsPath = s.path(QStringLiteral("/etc/davfs2/secrets"));
    QString secrets;
    bool inSecrets = false;
    if (readFile(secretsPath, &secrets)) {
        const QString without = withoutBlock(secrets, id, &inSecrets);
        if (inSecrets)
            writeFile(secretsPath, without, kPrivate);
    }
    QDir().rmdir(mountPoint); // only when empty
    run(s.systemctl, { QStringLiteral("daemon-reload") }, 30000);
    answer({ { QStringLiteral("ok"), true }, { QStringLiteral("id"), id }, { QStringLiteral("mountPoint"), mountPoint } });
    return 0;
}

} // namespace

int main(int argc, char *argv[])
{
    umask(077);
    QCoreApplication app(argc, argv);
    Setup s;

    uid_t uid = 0;
    if (geteuid() == 0) {
        bool ok = false;
        uid = qEnvironmentVariable("PKEXEC_UID").toUInt(&ok);
        if (!ok || uid == 0)
            return fail(QStringLiteral("crow-netdrive-helper is run by Crow Files through pkexec"));
    } else {
        // Not root: only as a test, against a stand-in root folder.
        s.root = qEnvironmentVariable("CROW_NETDRIVE_ROOT");
        if (s.root.isEmpty() || !QFileInfo(s.root).isDir())
            return fail(QStringLiteral("crow-netdrive-helper must run as root"));
        s.testing = true;
        uid = getuid();
        for (const auto &[var, target] : { std::pair { "CROW_NETDRIVE_SYSTEMCTL", &s.systemctl },
                                           std::pair { "CROW_NETDRIVE_JOURNALCTL", &s.journalctl },
                                           std::pair { "CROW_NETDRIVE_PACMAN", &s.pacman } })
            if (qEnvironmentVariableIsSet(var))
                *target = qEnvironmentVariable(var);
        if (qEnvironmentVariableIsSet("CROW_NETDRIVE_BIN_DIR"))
            s.binDirs = { qEnvironmentVariable("CROW_NETDRIVE_BIN_DIR") };
    }
    const passwd *pw = getpwuid(uid);
    if (!pw)
        return fail(QStringLiteral("unknown user"));
    s.owner.uid = uid;
    s.owner.gid = pw->pw_gid;
    s.owner.home = s.testing && qEnvironmentVariableIsSet("CROW_NETDRIVE_HOME") ? qEnvironmentVariable("CROW_NETDRIVE_HOME")
                                                                                 : QString::fromLocal8Bit(pw->pw_dir);

    QFile in;
    if (!in.open(stdin, QIODevice::ReadOnly))
        return fail(QStringLiteral("no request"));
    const QByteArray bytes = in.read(65536);
    QJsonParseError parseError;
    const QJsonObject request = QJsonDocument::fromJson(bytes, &parseError).object();
    if (parseError.error != QJsonParseError::NoError)
        return fail(QStringLiteral("the request isn't readable"));
    const QString action = request.value(QLatin1String("action")).toString();
    openMountRoot(s, false); // mends a /mnt/network made private by an earlier version
    if (action == QLatin1String("edit"))
        return edit(s, request);
    if (action == QLatin1String("add"))
        return add(s, request);
    if (action == QLatin1String("remove"))
        return remove(s, request);
    return fail(QStringLiteral("unknown action"));
}
