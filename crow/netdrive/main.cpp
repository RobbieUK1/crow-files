// crow-netdrive: permanent network drives, run as the owner (spec: "Network
// drives"). Checks what it can first, then asks for an admin password
// (pkexec) to run crow-netdrive-helper, which does the writing.
//
//   crow-netdrive list [--json]
//   crow-netdrive shares SERVER [--user USER]     (password on stdin with --user)
//   crow-netdrive add [--json]                    (the request as JSON on stdin)
//   crow-netdrive edit ID [--json]                (the same; no password keeps it)
//   crow-netdrive remove ID [--json]

#include "NetDrives.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QTextStream>
#include <QUrl>

#include <cstdio>

using namespace crow::netdrive;

namespace {

QTextStream &out()
{
    static QTextStream s(stdout);
    return s;
}

QTextStream &err()
{
    static QTextStream s(stderr);
    return s;
}

QString program(const char *variable, const QString &fallback)
{
    return qEnvironmentVariableIsSet(variable) ? qEnvironmentVariable(variable) : fallback;
}

// Tests stand in a folder for / (as the helper does).
QString fstabPath()
{
    return qEnvironmentVariable("CROW_NETDRIVE_ROOT") + QStringLiteral("/etc/fstab");
}

QString readAll(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
}

QStringList mountedPoints()
{
    QStringList points;
    for (const QString &line : readAll(QStringLiteral("/proc/self/mountinfo")).split(QLatin1Char('\n'))) {
        const QStringList f = line.split(QLatin1Char(' '));
        if (f.size() > 4)
            points << fstabUnescape(f.at(4));
    }
    return points;
}

struct Ran
{
    bool started = false;
    int code = -1;
    QString output;
};

Ran run(const QString &prog, const QStringList &args, const QByteArray &input, int timeoutMs)
{
    Ran r;
    QProcess p;
    p.setProcessChannelMode(QProcess::MergedChannels);
    p.start(prog, args);
    if (!p.waitForStarted(5000))
        return r;
    r.started = true;
    p.write(input);
    p.closeWriteChannel();
    if (!p.waitForFinished(timeoutMs)) {
        p.kill();
        p.waitForFinished(2000);
        r.output = QStringLiteral("no answer after %1 s").arg(timeoutMs / 1000);
        return r;
    }
    r.code = p.exitStatus() == QProcess::NormalExit ? p.exitCode() : -1;
    r.output = QString::fromUtf8(p.readAll()).trimmed();
    return r;
}

// An smbclient sign-in file, private, removed when it goes out of scope.
struct SmbAuth
{
    QTemporaryFile file;
    explicit SmbAuth(const QString &user, const QString &password, const QString &domain)
        : file(QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation) + QStringLiteral("/crow-netdrive-XXXXXX"))
    {
        if (!file.open())
            return;
        file.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
        QString text = QStringLiteral("username = %1\npassword = %2\n").arg(user, password);
        if (!domain.isEmpty())
            text += QStringLiteral("domain = %1\n").arg(domain);
        file.write(text.toUtf8());
        file.flush();
    }
};

QString smbProblem(const QString &said)
{
    if (said.contains(QLatin1String("NT_STATUS_LOGON_FAILURE")) || said.contains(QLatin1String("NT_STATUS_ACCESS_DENIED")))
        return QStringLiteral("the server refused the user name or password");
    if (said.contains(QLatin1String("NT_STATUS_BAD_NETWORK_NAME")))
        return QStringLiteral("the server has no share by that name");
    if (said.contains(QLatin1String("NT_STATUS_HOST_UNREACHABLE")) || said.contains(QLatin1String("NT_STATUS_IO_TIMEOUT"))
        || said.contains(QLatin1String("NT_STATUS_CONNECTION_REFUSED")) || said.contains(QLatin1String("Connection to"))
        || said.contains(QLatin1String("NT_STATUS_UNSUCCESSFUL")) || said.contains(QLatin1String("not resolve")))
        return QStringLiteral("the server couldn't be reached");
    return said.section(QLatin1Char('\n'), -1);
}

// What can be checked as the owner, before asking for an admin password.
QString check(const Drive &d, const QString &password)
{
    switch (d.kind) {
    case Kind::Smb: {
        const QString smbclient = program("CROW_SMBCLIENT", QStringLiteral("smbclient"));
        SmbAuth auth(d.user, password, d.domain);
        const Ran r = run(smbclient, { QStringLiteral("//%1/%2").arg(d.server, d.path), QStringLiteral("-A"), auth.file.fileName(),
                                       QStringLiteral("-t"), QStringLiteral("10"), QStringLiteral("-c"), QStringLiteral("ls") },
                          {}, 30000);
        if (!r.started)
            return {}; // no smbclient: the helper's own mount test is the check
        return r.code == 0 ? QString() : smbProblem(r.output);
    }
    case Kind::WebDav: {
        const QString curl = program("CROW_CURL", QStringLiteral("curl"));
        QString credentials = d.user + QLatin1Char(':') + password;
        credentials.replace(QLatin1Char('\\'), QStringLiteral("\\\\")).replace(QLatin1Char('"'), QStringLiteral("\\\""));
        const Ran r = run(curl, { QStringLiteral("-sS"), QStringLiteral("-o"), QStringLiteral("/dev/null"), QStringLiteral("-w"),
                                  QStringLiteral("%{http_code}"), QStringLiteral("-X"), QStringLiteral("PROPFIND"), QStringLiteral("-H"),
                                  QStringLiteral("Depth: 0"), QStringLiteral("--max-time"), QStringLiteral("15"), QStringLiteral("-K"),
                                  QStringLiteral("-"), d.server },
                          (QStringLiteral("user = \"") + credentials + QStringLiteral("\"\n")).toUtf8(), 30000);
        if (!r.started)
            return {};
        const QString code = r.output.right(3);
        if (code == QLatin1String("401") || code == QLatin1String("403"))
            return QStringLiteral("the server refused the user name or password");
        if (code == QLatin1String("404"))
            return QStringLiteral("there's nothing at that address");
        if (code == QLatin1String("000") || r.code != 0)
            return QStringLiteral("the address couldn't be reached");
        if (!code.startsWith(QLatin1Char('2')))
            return QStringLiteral("the address answered %1, not as WebDAV").arg(code);
        return {};
    }
    case Kind::Sftp: {
        const QString ssh = program("CROW_SSH", QStringLiteral("ssh"));
        QStringList args { QStringLiteral("-o"), QStringLiteral("BatchMode=yes"), QStringLiteral("-o"), QStringLiteral("ConnectTimeout=10"),
                           QStringLiteral("-o"), QStringLiteral("StrictHostKeyChecking=yes"), QStringLiteral("-i"), d.identityFile };
        if (d.port > 0)
            args << QStringLiteral("-p") << QString::number(d.port);
        args << QStringLiteral("%1@%2").arg(d.user, d.server) << QStringLiteral("true");
        const Ran r = run(ssh, args, {}, 30000);
        if (!r.started)
            return QStringLiteral("ssh isn't installed");
        if (r.code == 0)
            return {};
        if (r.output.contains(QLatin1String("Host key verification failed")))
            return QStringLiteral("this computer doesn't know the server's key yet: connect once in a terminal with "
                                  "ssh %1@%2, answer yes, then try again").arg(d.user, d.server);
        if (r.output.contains(QLatin1String("Permission denied")))
            return QStringLiteral("the server didn't accept that SSH key (add it to the server's authorized_keys)");
        return QStringLiteral("couldn't log in: %1").arg(r.output.section(QLatin1Char('\n'), -1));
    }
    case Kind::Nfs:
        return {};
    }
    return {};
}

QString bookmarksFile()
{
    const QString override = qEnvironmentVariable("OMANTA_BOOKMARKS_FILE");
    return override.isEmpty() ? QDir::homePath() + QStringLiteral("/.config/gtk-3.0/bookmarks") : override;
}

QString bookmarkUrl(const QString &mountPoint)
{
    return QString::fromUtf8(QUrl::fromLocalFile(mountPoint).toEncoded());
}

void addBookmark(const QString &mountPoint, const QString &name)
{
    const QString file = bookmarksFile();
    QString text = readAll(file);
    const QString url = bookmarkUrl(mountPoint);
    for (const QString &line : text.split(QLatin1Char('\n')))
        if (line.section(QLatin1Char(' '), 0, 0) == url)
            return;
    if (!text.isEmpty() && !text.endsWith(QLatin1Char('\n')))
        text += QLatin1Char('\n');
    text += url + QLatin1Char(' ') + name + QLatin1Char('\n');
    QDir().mkpath(QFileInfo(file).absolutePath());
    QSaveFile f(file);
    if (f.open(QIODevice::WriteOnly)) {
        f.write(text.toUtf8());
        f.commit();
    }
}

void removeBookmark(const QString &mountPoint)
{
    const QString file = bookmarksFile();
    const QString text = readAll(file);
    if (text.isEmpty())
        return;
    const QString url = bookmarkUrl(mountPoint);
    QStringList kept;
    for (const QString &line : text.split(QLatin1Char('\n')))
        if (line.section(QLatin1Char(' '), 0, 0) != url)
            kept << line;
    QSaveFile f(file);
    if (f.open(QIODevice::WriteOnly)) {
        f.write(kept.join(QLatin1Char('\n')).toUtf8());
        f.commit();
    }
}

// Runs the helper as root, through pkexec (tests: a stand-in).
QJsonObject helper(const QJsonObject &request)
{
    const QString pkexec = program("CROW_NETDRIVE_PKEXEC", QStringLiteral("/usr/bin/pkexec"));
    const QString path = program("CROW_NETDRIVE_HELPER", QStringLiteral("/usr/lib/crow-files/crow-netdrive-helper"));
    const Ran r = run(pkexec, { path }, QJsonDocument(request).toJson(QJsonDocument::Compact), 15 * 60000);
    if (!r.started)
        return { { QStringLiteral("ok"), false }, { QStringLiteral("error"), QStringLiteral("pkexec isn't installed") } };
    // pkexec: 126 = the password prompt was dismissed, 127 = not allowed.
    if (r.code == 126 || r.code == 127)
        return { { QStringLiteral("ok"), false }, { QStringLiteral("error"), QStringLiteral("no admin password was given, so nothing was changed") },
                 { QStringLiteral("cancelled"), true } };
    const QString last = r.output.section(QLatin1Char('\n'), -1);
    const QJsonObject answer = QJsonDocument::fromJson(last.toUtf8()).object();
    if (answer.isEmpty())
        return { { QStringLiteral("ok"), false }, { QStringLiteral("error"), r.output.isEmpty() ? QStringLiteral("the helper failed") : last } };
    return answer;
}

void report(const QJsonObject &result, bool json, const QString &success)
{
    if (json) {
        out() << QJsonDocument(result).toJson(QJsonDocument::Compact) << "\n";
        return;
    }
    if (result.value(QLatin1String("ok")).toBool())
        out() << success << "\n";
    else
        err() << "crow-netdrive: " << result.value(QLatin1String("error")).toString() << "\n";
}

int list(bool json)
{
    const QString fstab = readAll(fstabPath());
    const QStringList mounted = mountedPoints();
    QJsonArray drives, others;
    for (const Listed &l : listDrives(fstab))
        drives.append(QJsonObject { { QStringLiteral("id"), l.id }, { QStringLiteral("name"), l.name },
                                    { QStringLiteral("kind"), kindName(l.kind) }, { QStringLiteral("source"), l.source },
                                    { QStringLiteral("mountPoint"), l.mountPoint },
                                    { QStringLiteral("connected"), mounted.contains(l.mountPoint) },
                                    { QStringLiteral("drive"), toJson(l.drive) } });
    for (const Listed &l : otherNetworkMounts(fstab))
        others.append(QJsonObject { { QStringLiteral("name"), l.name }, { QStringLiteral("kind"), kindName(l.kind) },
                                    { QStringLiteral("source"), l.source }, { QStringLiteral("mountPoint"), l.mountPoint },
                                    { QStringLiteral("connected"), mounted.contains(l.mountPoint) } });
    // SSH keys for SFTP: private keys in ~/.ssh with a .pub beside them.
    QJsonArray keys;
    const QDir ssh(QDir::homePath() + QStringLiteral("/.ssh"));
    for (const QString &pub : ssh.entryList({ QStringLiteral("*.pub") }, QDir::Files, QDir::Name)) {
        const QString key = ssh.filePath(pub.chopped(4));
        if (QFileInfo(key).isFile())
            keys.append(key);
    }
    if (json) {
        out() << QJsonDocument(QJsonObject { { QStringLiteral("drives"), drives }, { QStringLiteral("others"), others },
                                             { QStringLiteral("keys"), keys } })
                     .toJson(QJsonDocument::Compact)
              << "\n";
        return 0;
    }
    if (drives.isEmpty())
        out() << "No network drives added in Crow Files.\n";
    for (const QJsonValue &v : drives) {
        const QJsonObject o = v.toObject();
        out() << o.value(QLatin1String("id")).toString() << "  " << o.value(QLatin1String("name")).toString() << "  ("
              << o.value(QLatin1String("kind")).toString() << " " << o.value(QLatin1String("source")).toString() << " at "
              << o.value(QLatin1String("mountPoint")).toString() << ")"
              << (o.value(QLatin1String("connected")).toBool() ? "  connected" : "") << "\n";
    }
    if (!others.isEmpty()) {
        out() << "\nSet up by hand (not managed here):\n";
        for (const QJsonValue &v : others) {
            const QJsonObject o = v.toObject();
            out() << "  " << o.value(QLatin1String("source")).toString() << " at "
                  << o.value(QLatin1String("mountPoint")).toString() << "\n";
        }
    }
    return 0;
}

int shares(const QString &server, const QString &user, bool json)
{
    Drive probe;
    probe.id = QStringLiteral("probe");
    probe.name = QStringLiteral("probe");
    probe.kind = Kind::Nfs;
    probe.server = server;
    probe.path = QStringLiteral("/");
    if (!problemWith(probe).isEmpty()) {
        err() << "crow-netdrive: “" << server << "” isn't a server name or address\n";
        return 1;
    }
    const QString smbclient = program("CROW_SMBCLIENT", QStringLiteral("smbclient"));
    QStringList args { QStringLiteral("-L"), QStringLiteral("//") + server, QStringLiteral("-g"), QStringLiteral("-t"), QStringLiteral("10") };
    std::unique_ptr<SmbAuth> auth;
    if (user.isEmpty()) {
        args << QStringLiteral("-N");
    } else {
        QFile in;
        in.open(stdin, QIODevice::ReadOnly);
        const QString password = QString::fromUtf8(in.readLine(1024)).chopped(0).trimmed();
        auth = std::make_unique<SmbAuth>(user, password, QString());
        args << QStringLiteral("-A") << auth->file.fileName();
    }
    const Ran r = run(smbclient, args, {}, 30000);
    QStringList found;
    for (const QString &line : r.output.split(QLatin1Char('\n'))) {
        const QStringList f = line.split(QLatin1Char('|'));
        if (f.size() >= 2 && f.at(0) == QLatin1String("Disk") && !f.at(1).endsWith(QLatin1Char('$')))
            found << f.at(1);
    }
    if (found.isEmpty() && r.code != 0) {
        const QString why = r.started ? smbProblem(r.output) : QStringLiteral("smbclient isn't installed");
        if (json)
            out() << QJsonDocument(QJsonObject { { QStringLiteral("ok"), false }, { QStringLiteral("error"), why } }).toJson(QJsonDocument::Compact) << "\n";
        else
            err() << "crow-netdrive: " << why << "\n";
        return 1;
    }
    if (json)
        out() << QJsonDocument(QJsonObject { { QStringLiteral("ok"), true }, { QStringLiteral("shares"), QJsonArray::fromStringList(found) } })
                     .toJson(QJsonDocument::Compact)
              << "\n";
    else
        for (const QString &s : found)
            out() << s << "\n";
    return 0;
}

// add, and edit (with the drive's id): checks the sign-in, then asks the helper.
int addOrEdit(const QString &id, bool json)
{
    QFile in;
    in.open(stdin, QIODevice::ReadOnly);
    const QJsonObject request = QJsonDocument::fromJson(in.read(65536)).object();
    const QJsonObject drive = request.value(QLatin1String("drive")).toObject();
    const QString password = request.value(QLatin1String("password")).toString();
    const bool editing = !id.isEmpty();

    bool known = false;
    Drive d = driveFromJson(drive, &known);
    if (!known) {
        report({ { QStringLiteral("ok"), false }, { QStringLiteral("error"), QStringLiteral("unknown kind of drive") } }, json, {});
        return 1;
    }
    d.id = editing ? id : QStringLiteral("check");
    // Editing an SMB or WebDAV drive without a password keeps the saved one
    // (only root can read it, so the sign-in is checked by connecting).
    const bool keepPassword = editing && password.isEmpty() && (d.kind == Kind::Smb || d.kind == Kind::WebDav);
    QString problem = problemWith(d);
    if (problem.isEmpty() && !keepPassword)
        problem = problemWithPassword(d.kind, password);
    if (problem.isEmpty() && !keepPassword)
        problem = check(d, password);
    if (!problem.isEmpty()) {
        report({ { QStringLiteral("ok"), false }, { QStringLiteral("error"), problem } }, json, {});
        return 1;
    }

    QJsonObject toHelper { { QStringLiteral("action"), editing ? QStringLiteral("edit") : QStringLiteral("add") },
                           { QStringLiteral("drive"), drive }, { QStringLiteral("password"), password } };
    if (editing) {
        toHelper.insert(QStringLiteral("id"), id);
        toHelper.insert(QStringLiteral("keepPassword"), keepPassword);
    }
    const QJsonObject result = helper(toHelper);
    if (result.value(QLatin1String("ok")).toBool()) {
        const QString mountPoint = result.value(QLatin1String("mountPoint")).toString();
        if (editing)
            removeBookmark(mountPoint); // then added again with the new name
        addBookmark(mountPoint, result.value(QLatin1String("name")).toString());
    }
    report(result, json, QStringLiteral("%1 %2 at %3").arg(editing ? QStringLiteral("Changed") : QStringLiteral("Added"),
                                                           result.value(QLatin1String("name")).toString(),
                                                           result.value(QLatin1String("mountPoint")).toString()));
    return result.value(QLatin1String("ok")).toBool() ? 0 : 1;
}

int remove(const QString &id, bool json)
{
    const QJsonObject result = helper({ { QStringLiteral("action"), QStringLiteral("remove") }, { QStringLiteral("id"), id } });
    if (result.value(QLatin1String("ok")).toBool())
        removeBookmark(result.value(QLatin1String("mountPoint")).toString());
    report(result, json, QStringLiteral("Removed %1").arg(id));
    return result.value(QLatin1String("ok")).toBool() ? 0 : 1;
}

void usage()
{
    err() << "Usage:\n"
             "  crow-netdrive list [--json]\n"
             "  crow-netdrive shares SERVER [--user USER] [--json]   (password on stdin with --user)\n"
             "  crow-netdrive add [--json]                           (the drive as JSON on stdin)\n"
             "  crow-netdrive edit ID [--json]                       (the same; no password keeps it)\n"
             "  crow-netdrive remove ID [--json]\n"
             "\nPermanent network drives (SMB, NFS, SFTP, WebDAV) in /etc/fstab, added and removed\n"
             "with an admin password, and changed. See Crow Files' README.\n";
}

} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    QStringList args = app.arguments().mid(1);
    const bool json = args.removeAll(QStringLiteral("--json")) > 0;
    QString user;
    if (const qsizetype at = args.indexOf(QStringLiteral("--user")); at >= 0 && at + 1 < args.size()) {
        user = args.at(at + 1);
        args.remove(at, 2);
    }
    const QString command = args.value(0);
    if (command == QLatin1String("list") && args.size() == 1)
        return list(json);
    if (command == QLatin1String("shares") && args.size() == 2)
        return shares(args.at(1), user, json);
    if (command == QLatin1String("add") && args.size() == 1)
        return addOrEdit({}, json);
    if (command == QLatin1String("edit") && args.size() == 2 && !args.at(1).isEmpty())
        return addOrEdit(args.at(1), json);
    if (command == QLatin1String("remove") && args.size() == 2)
        return remove(args.at(1), json);
    usage();
    return 2;
}
