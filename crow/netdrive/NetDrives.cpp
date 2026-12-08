#include "NetDrives.h"

#include <QRegularExpression>
#include <QSet>

#include <algorithm>

namespace crow::netdrive {

namespace {

const QString kBeginPrefix = QStringLiteral("# >>> crow-files network drive ");
const QString kEndPrefix = QStringLiteral("# <<< crow-files network drive ");
const QString kNameComment = QStringLiteral("# name: ");
const QString kKindComment = QStringLiteral("# kind: ");
const QString kUserComment = QStringLiteral("# user: ");
const QString kDomainComment = QStringLiteral("# domain: ");

bool hasControl(const QString &text)
{
    for (const QChar c : text)
        if (c.unicode() < 0x20 || c.unicode() == 0x7f)
            return true;
    return false;
}

bool matches(const QString &pattern, const QString &text)
{
    return QRegularExpression(QStringLiteral("^(?:") + pattern + QStringLiteral(")$")).match(text).hasMatch();
}

// A host name, an IPv4 address, or [an IPv6 address].
bool validHost(const QString &host)
{
    return matches(QStringLiteral("[A-Za-z0-9](?:[A-Za-z0-9.-]{0,251}[A-Za-z0-9])?"), host)
           || matches(QStringLiteral("\\[[0-9A-Fa-f:.]{2,45}\\]"), host);
}

QString quoteSecret(const QString &text)
{
    QString out = text;
    out.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    out.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    return QLatin1Char('"') + out + QLatin1Char('"');
}

// Splits a davfs2 secrets line: words apart by spaces, "quoted" ones with
// \\ and \" inside.
QStringList secretWords(const QString &line)
{
    QStringList words;
    QString word;
    bool quoted = false, any = false;
    for (qsizetype i = 0; i < line.size(); ++i) {
        const QChar c = line.at(i);
        if (quoted) {
            if (c == QLatin1Char('\\') && i + 1 < line.size())
                word += line.at(++i);
            else if (c == QLatin1Char('"'))
                quoted = false;
            else
                word += c;
        } else if (c == QLatin1Char('"')) {
            quoted = any = true;
        } else if (c.isSpace()) {
            if (any)
                words << word;
            word.clear();
            any = false;
        } else {
            word += c;
            any = true;
        }
    }
    if (any)
        words << word;
    return words;
}

// The details of a managed block's fstab line, for editing.
void readDetails(Drive *d, const QString &source, const QString &options)
{
    switch (d->kind) {
    case Kind::Smb:
        if (source.startsWith(QLatin1String("//"))) {
            d->server = source.mid(2).section(QLatin1Char('/'), 0, 0);
            d->path = source.mid(2).section(QLatin1Char('/'), 1);
        }
        break;
    case Kind::Nfs:
        if (const qsizetype at = source.indexOf(QLatin1String(":/")); at > 0) {
            d->server = source.left(at);
            d->path = source.mid(at + 1);
        }
        break;
    case Kind::Sftp: {
        const qsizetype atSign = source.indexOf(QLatin1Char('@'));
        d->user = source.left(std::max<qsizetype>(atSign, 0));
        const QString rest = source.mid(atSign + 1);
        const qsizetype colon = rest.startsWith(QLatin1Char('[')) ? rest.indexOf(QLatin1String("]:")) + 1 : rest.indexOf(QLatin1Char(':'));
        d->server = colon > 0 ? rest.left(colon) : rest;
        d->path = colon > 0 ? rest.mid(colon + 1) : QString();
        for (const QString &option : options.split(QLatin1Char(','))) {
            if (option.startsWith(QLatin1String("IdentityFile=")))
                d->identityFile = option.mid(13);
            else if (option.startsWith(QLatin1String("port=")))
                d->port = option.mid(5).toInt();
        }
        break;
    }
    case Kind::WebDav:
        d->server = source;
        break;
    }
}

} // namespace

QJsonObject toJson(const Drive &d)
{
    QJsonObject o { { QStringLiteral("kind"), kindName(d.kind) }, { QStringLiteral("name"), d.name },
                    { QStringLiteral("server"), d.server }, { QStringLiteral("path"), d.path },
                    { QStringLiteral("user"), d.user }, { QStringLiteral("domain"), d.domain },
                    { QStringLiteral("port"), d.port }, { QStringLiteral("identityFile"), d.identityFile } };
    if (!d.id.isEmpty())
        o.insert(QStringLiteral("id"), d.id);
    return o;
}

Drive driveFromJson(const QJsonObject &in, bool *ok)
{
    Drive d;
    *ok = kindFromName(in.value(QLatin1String("kind")).toString(), &d.kind);
    d.id = in.value(QLatin1String("id")).toString();
    d.name = in.value(QLatin1String("name")).toString().trimmed();
    d.server = in.value(QLatin1String("server")).toString().trimmed();
    d.path = in.value(QLatin1String("path")).toString();
    d.user = in.value(QLatin1String("user")).toString().trimmed();
    d.domain = in.value(QLatin1String("domain")).toString().trimmed();
    d.port = in.value(QLatin1String("port")).toInt();
    d.identityFile = in.value(QLatin1String("identityFile")).toString();
    return d;
}

QString smbPassword(const QString &credentials)
{
    for (const QString &line : credentials.split(QLatin1Char('\n')))
        if (line.startsWith(QLatin1String("password=")))
            return line.mid(9);
    return {};
}

QString davfsPassword(const QString &secrets, const QString &id)
{
    bool inside = false;
    for (const QString &raw : secrets.split(QLatin1Char('\n'))) {
        const QString line = raw.trimmed();
        if (line == blockBegin(id)) {
            inside = true;
        } else if (inside && line == blockEnd(id)) {
            return {};
        } else if (inside && !line.isEmpty() && !line.startsWith(QLatin1Char('#'))) {
            const QStringList words = secretWords(line);
            return words.size() >= 3 ? words.at(2) : QString();
        }
    }
    return {};
}

QString kindName(Kind kind)
{
    switch (kind) {
    case Kind::Smb: return QStringLiteral("smb");
    case Kind::Nfs: return QStringLiteral("nfs");
    case Kind::Sftp: return QStringLiteral("sftp");
    case Kind::WebDav: return QStringLiteral("webdav");
    }
    return {};
}

bool kindFromName(const QString &name, Kind *kind)
{
    for (Kind k : { Kind::Smb, Kind::Nfs, Kind::Sftp, Kind::WebDav })
        if (kindName(k) == name) {
            *kind = k;
            return true;
        }
    return false;
}

QString fsType(Kind kind)
{
    switch (kind) {
    case Kind::Smb: return QStringLiteral("cifs");
    case Kind::Nfs: return QStringLiteral("nfs");
    case Kind::Sftp: return QStringLiteral("fuse.sshfs");
    case Kind::WebDav: return QStringLiteral("davfs");
    }
    return {};
}

QString package(Kind kind)
{
    switch (kind) {
    case Kind::Smb: return QStringLiteral("cifs-utils");
    case Kind::Nfs: return QStringLiteral("nfs-utils");
    case Kind::Sftp: return QStringLiteral("sshfs");
    case Kind::WebDav: return QStringLiteral("davfs2");
    }
    return {};
}

QString mountProgram(Kind kind)
{
    switch (kind) {
    case Kind::Smb: return QStringLiteral("mount.cifs");
    case Kind::Nfs: return QStringLiteral("mount.nfs");
    case Kind::Sftp: return QStringLiteral("sshfs");
    case Kind::WebDav: return QStringLiteral("mount.davfs");
    }
    return {};
}

QString problemWith(const Drive &d)
{
    if (!matches(QStringLiteral("[a-z0-9_]{1,40}"), d.id))
        return QStringLiteral("the drive's id must be 1 to 40 of a-z, 0-9 and _");
    if (d.name.trimmed().isEmpty() || d.name.size() > 60 || hasControl(d.name))
        return QStringLiteral("give the drive a name (up to 60 characters)");
    if (hasControl(d.server) || hasControl(d.path) || hasControl(d.user) || hasControl(d.domain)
        || hasControl(d.identityFile))
        return QStringLiteral("there's a line break or control character in one of the boxes");

    switch (d.kind) {
    case Kind::Smb:
        if (!validHost(d.server))
            return QStringLiteral("“%1” isn't a server name or address").arg(d.server);
        // Windows' rules for share names.
        if (d.path.isEmpty() || d.path.size() > 80 || matches(QStringLiteral(".*[/\\\\\\[\\]:|<>+=;,*?\"].*"), d.path))
            return QStringLiteral("“%1” isn't a share name (no / \\ [ ] : | < > + = ; , * ? \")").arg(d.path);
        if (d.user.isEmpty())
            return QStringLiteral("enter the user name for the share (for guest access: guest)");
        if (d.user.size() > 64 || matches(QStringLiteral(".*[\\s,=\\\\/].*"), d.user))
            return QStringLiteral("“%1” isn't a user name for SMB").arg(d.user);
        if (!d.domain.isEmpty() && !matches(QStringLiteral("[A-Za-z0-9._-]{1,64}"), d.domain))
            return QStringLiteral("“%1” isn't a domain or workgroup name").arg(d.domain);
        break;
    case Kind::Nfs:
        if (!validHost(d.server))
            return QStringLiteral("“%1” isn't a server name or address").arg(d.server);
        if (!d.path.startsWith(QLatin1Char('/')) || d.path.size() > 400 || d.path.contains(QLatin1Char('#')))
            return QStringLiteral("the NFS folder must start with / (for example /volume1/photos)");
        break;
    case Kind::Sftp:
        if (!validHost(d.server))
            return QStringLiteral("“%1” isn't a server name or address").arg(d.server);
        if (!matches(QStringLiteral("[A-Za-z0-9._][A-Za-z0-9._-]{0,63}"), d.user))
            return QStringLiteral("“%1” isn't a user name for SSH").arg(d.user);
        if (d.port < 0 || d.port > 65535)
            return QStringLiteral("the port must be from 1 to 65535");
        if (d.path.size() > 400 || d.path.contains(QLatin1Char('#')))
            return QStringLiteral("that folder can't be used");
        if (!matches(QStringLiteral("/[A-Za-z0-9._/@+-]+"), d.identityFile) || d.identityFile.contains(QStringLiteral("..")))
            return QStringLiteral("choose an SSH key from your .ssh folder");
        break;
    case Kind::WebDav:
        if (!matches(QStringLiteral("https?://[^\\s\"\\\\#,]{3,500}"), d.server))
            return QStringLiteral("enter the WebDAV address, starting https://");
        if (d.user.isEmpty() || d.user.size() > 128 || matches(QStringLiteral(".*[\\s\"\\\\].*"), d.user))
            return QStringLiteral("enter the user name for the WebDAV address");
        break;
    }
    return {};
}

QString problemWithPassword(Kind kind, const QString &password)
{
    if (kind == Kind::Nfs || kind == Kind::Sftp)
        return {};
    if (password.size() > 256)
        return QStringLiteral("the password is too long");
    if (password.contains(QLatin1Char('\n')) || password.contains(QLatin1Char('\r'))
        || password.contains(QChar(0)))
        return QStringLiteral("the password can't contain a line break");
    return {};
}

QString makeId(const QString &name, const QStringList &taken)
{
    QString base;
    for (const QChar c : name.toLower().normalized(QString::NormalizationForm_KD)) {
        if ((c >= QLatin1Char('a') && c <= QLatin1Char('z')) || (c >= QLatin1Char('0') && c <= QLatin1Char('9')))
            base += c;
        else if (c.category() == QChar::Mark_NonSpacing)
            continue;
        else if (!base.endsWith(QLatin1Char('_')))
            base += QLatin1Char('_');
    }
    while (base.startsWith(QLatin1Char('_')))
        base.remove(0, 1);
    base = base.left(34);
    while (base.endsWith(QLatin1Char('_')))
        base.chop(1);
    if (base.isEmpty())
        base = QStringLiteral("drive");
    QString id = base;
    for (int n = 2; taken.contains(id); ++n)
        id = base + QLatin1Char('_') + QString::number(n);
    return id;
}

QString fstabEscape(const QString &text)
{
    QString out;
    for (const QChar c : text) {
        if (c == QLatin1Char(' '))
            out += QStringLiteral("\\040");
        else if (c == QLatin1Char('\t'))
            out += QStringLiteral("\\011");
        else if (c == QLatin1Char('\\'))
            out += QStringLiteral("\\134");
        else
            out += c;
    }
    return out;
}

QString fstabUnescape(const QString &text)
{
    QString out;
    for (qsizetype i = 0; i < text.size(); ++i) {
        if (text.at(i) == QLatin1Char('\\') && i + 3 < text.size()) {
            const QString octal = text.mid(i + 1, 3);
            bool ok = false;
            const int value = octal.toInt(&ok, 8);
            if (ok && octal.size() == 3) {
                out += QChar(value);
                i += 3;
                continue;
            }
        }
        out += text.at(i);
    }
    return out;
}

QString source(const Drive &d)
{
    switch (d.kind) {
    case Kind::Smb:
        return QStringLiteral("//%1/%2").arg(d.server, d.path);
    case Kind::Nfs:
        return QStringLiteral("%1:%2").arg(d.server, d.path);
    case Kind::Sftp:
        return QStringLiteral("%1@%2:%3").arg(d.user, d.server, d.path);
    case Kind::WebDav:
        return d.server;
    }
    return {};
}

QString fstabLine(const Drive &d, const QString &mountPoint, const Owner &owner, const QString &credentialsFile)
{
    const QString common = QStringLiteral("_netdev,nofail,x-systemd.automount,x-systemd.mount-timeout=30");
    const QString ids = QStringLiteral("uid=%1,gid=%2").arg(owner.uid).arg(owner.gid);
    QString options;
    switch (d.kind) {
    case Kind::Smb:
        options = QStringLiteral("credentials=%1,%2,iocharset=utf8,file_mode=0664,dir_mode=0775,%3")
                      .arg(credentialsFile, ids, common);
        break;
    case Kind::Nfs:
        options = QStringLiteral("soft,timeo=100,%1").arg(common);
        break;
    case Kind::Sftp:
        options = QStringLiteral("allow_other,%1,IdentityFile=%2,UserKnownHostsFile=%3/.ssh/known_hosts,"
                                 "StrictHostKeyChecking=yes,reconnect,ServerAliveInterval=15,ServerAliveCountMax=3,%4")
                      .arg(ids, d.identityFile, owner.home, common);
        if (d.port > 0 && d.port != 22)
            options += QStringLiteral(",port=%1").arg(d.port);
        break;
    case Kind::WebDav:
        options = QStringLiteral("%1,file_mode=0664,dir_mode=0775,%2").arg(ids, common);
        break;
    }
    return QStringLiteral("%1  %2  %3  %4  0  0")
        .arg(fstabEscape(source(d)), fstabEscape(mountPoint), fsType(d.kind), options);
}

QString blockBegin(const QString &id) { return kBeginPrefix + id; }
QString blockEnd(const QString &id) { return kEndPrefix + id; }

QString fstabBlock(const Drive &d, const QString &mountPoint, const Owner &owner, const QString &credentialsFile)
{
    return blockBegin(d.id) + QStringLiteral(" (added in Crow Files; remove it there)\n")
           + kNameComment + d.name + QLatin1Char('\n')
           + kKindComment + kindName(d.kind) + QLatin1Char('\n')
           + (d.kind == Kind::Smb || d.kind == Kind::WebDav ? kUserComment + d.user + QLatin1Char('\n') : QString())
           + (d.domain.isEmpty() ? QString() : kDomainComment + d.domain + QLatin1Char('\n'))
           + fstabLine(d, mountPoint, owner, credentialsFile) + QLatin1Char('\n')
           + blockEnd(d.id) + QLatin1Char('\n');
}

QString smbCredentials(const Drive &d, const QString &password)
{
    QString text = QStringLiteral("username=%1\npassword=%2\n").arg(d.user, password);
    if (!d.domain.isEmpty())
        text += QStringLiteral("domain=%1\n").arg(d.domain);
    return text;
}

QString davfsSecretsBlock(const Drive &d, const QString &mountPoint, const QString &password)
{
    return blockBegin(d.id) + QLatin1Char('\n')
           + fstabEscape(mountPoint) + QLatin1Char(' ') + quoteSecret(d.user) + QLatin1Char(' ') + quoteSecret(password)
           + QLatin1Char('\n') + blockEnd(d.id) + QLatin1Char('\n');
}

QList<Listed> listDrives(const QString &fstab)
{
    QList<Listed> out;
    Listed current;
    QString options;
    bool inside = false;
    for (const QString &raw : fstab.split(QLatin1Char('\n'))) {
        const QString line = raw.trimmed();
        if (line.startsWith(kBeginPrefix)) {
            current = Listed();
            options.clear();
            current.id = line.mid(kBeginPrefix.size()).section(QLatin1Char(' '), 0, 0);
            inside = true;
        } else if (inside && line.startsWith(kEndPrefix)) {
            current.drive.id = current.id;
            current.drive.name = current.name;
            current.drive.kind = current.kind;
            readDetails(&current.drive, current.source, options);
            if (!current.mountPoint.isEmpty())
                out << current;
            inside = false;
        } else if (inside && line.startsWith(kNameComment)) {
            current.name = line.mid(kNameComment.size());
        } else if (inside && line.startsWith(kKindComment)) {
            kindFromName(line.mid(kKindComment.size()), &current.kind);
        } else if (inside && line.startsWith(kUserComment)) {
            current.drive.user = line.mid(kUserComment.size());
        } else if (inside && line.startsWith(kDomainComment)) {
            current.drive.domain = line.mid(kDomainComment.size());
        } else if (inside && !line.isEmpty() && !line.startsWith(QLatin1Char('#'))) {
            const QStringList fields = line.split(QRegularExpression(QStringLiteral("\\s+")));
            if (fields.size() >= 3) {
                current.source = fstabUnescape(fields.at(0));
                current.mountPoint = fstabUnescape(fields.at(1));
                options = fields.value(3);
            }
        }
    }
    return out;
}

QList<Listed> otherNetworkMounts(const QString &fstab)
{
    QList<Listed> out;
    bool inside = false;
    for (const QString &raw : fstab.split(QLatin1Char('\n'))) {
        const QString line = raw.trimmed();
        if (line.startsWith(kBeginPrefix)) {
            inside = true;
            continue;
        }
        if (line.startsWith(kEndPrefix)) {
            inside = false;
            continue;
        }
        if (inside || line.isEmpty() || line.startsWith(QLatin1Char('#')))
            continue;
        const QStringList fields = line.split(QRegularExpression(QStringLiteral("\\s+")));
        if (fields.size() < 3)
            continue;
        const QString type = fields.at(2);
        Kind kind;
        if (type == QLatin1String("cifs") || type == QLatin1String("smb3"))
            kind = Kind::Smb;
        else if (type.startsWith(QLatin1String("nfs")))
            kind = Kind::Nfs;
        else if (type == QLatin1String("fuse.sshfs") || fields.at(0).startsWith(QLatin1String("sshfs#")))
            kind = Kind::Sftp;
        else if (type == QLatin1String("davfs"))
            kind = Kind::WebDav;
        else
            continue;
        Listed l;
        l.kind = kind;
        l.source = fstabUnescape(fields.at(0));
        l.mountPoint = fstabUnescape(fields.at(1));
        l.name = l.mountPoint.section(QLatin1Char('/'), -1);
        out << l;
    }
    return out;
}

bool withBlock(const QString &text, const QString &id, const QString &block, const QString &mountPoint,
               QString *out, QString *error)
{
    if (text.contains(blockBegin(id) + QLatin1Char(' ')) || text.contains(blockBegin(id) + QLatin1Char('\n'))) {
        *error = QStringLiteral("there is already a drive with the id %1").arg(id);
        return false;
    }
    const QString escaped = fstabEscape(mountPoint);
    for (const QString &raw : text.split(QLatin1Char('\n'))) {
        const QString line = raw.trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#')))
            continue;
        const QStringList fields = line.split(QRegularExpression(QStringLiteral("\\s+")));
        if (fields.size() >= 2 && (fields.at(1) == escaped || fields.at(0) == escaped)) {
            *error = QStringLiteral("%1 is already used in the file").arg(mountPoint);
            return false;
        }
    }
    QString result = text;
    if (!result.isEmpty() && !result.endsWith(QLatin1Char('\n')))
        result += QLatin1Char('\n');
    if (!result.isEmpty() && !result.endsWith(QStringLiteral("\n\n")))
        result += QLatin1Char('\n');
    result += block;
    *out = result;
    return true;
}

QString withoutBlock(const QString &text, const QString &id, bool *found)
{
    QStringList kept;
    bool inside = false;
    bool seen = false;
    const QStringList lines = text.split(QLatin1Char('\n'));
    for (qsizetype i = 0; i < lines.size(); ++i) {
        const QString line = lines.at(i).trimmed();
        if (!inside && (line == blockBegin(id) || line.startsWith(blockBegin(id) + QLatin1Char(' ')))) {
            inside = true;
            seen = true;
            // The blank line added in front of it goes too.
            if (!kept.isEmpty() && kept.last().trimmed().isEmpty())
                kept.removeLast();
            continue;
        }
        if (inside) {
            if (line == blockEnd(id))
                inside = false;
            continue;
        }
        kept << lines.at(i);
    }
    if (found)
        *found = seen;
    QString result = kept.join(QLatin1Char('\n'));
    if (text.endsWith(QLatin1Char('\n')) && !result.endsWith(QLatin1Char('\n')))
        result += QLatin1Char('\n');
    return result;
}

QString unitName(const QString &mountPoint)
{
    // systemd-escape --path: strip the slashes at either end, "/" -> "-",
    // anything but [A-Za-z0-9:_.] (and a leading ".") -> \xNN.
    QString path = mountPoint;
    while (path.startsWith(QLatin1Char('/')))
        path.remove(0, 1);
    while (path.endsWith(QLatin1Char('/')))
        path.chop(1);
    QString out;
    const QByteArray bytes = path.toUtf8();
    for (qsizetype i = 0; i < bytes.size(); ++i) {
        const char c = bytes.at(i);
        if (c == '/')
            out += QLatin1Char('-');
        else if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ':' || c == '_'
                 || (c == '.' && i > 0))
            out += QLatin1Char(c);
        else
            out += QStringLiteral("\\x%1").arg(uint(uchar(c)), 2, 16, QLatin1Char('0'));
    }
    return out;
}

} // namespace crow::netdrive
