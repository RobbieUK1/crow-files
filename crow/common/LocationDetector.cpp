#include "LocationDetector.h"

#include <QSet>
#include <QHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QUrl>

#include <algorithm>
#include <sys/stat.h>
#include <unistd.h>

namespace crow {

struct LocationDetector::LinkCache
{
    QMutex mutex;
    QHash<QString, QString> resolved;
};

namespace {

// mountinfo escapes space, tab, newline and backslash as \ooo.
QString unescapeMountField(const QByteArray &field)
{
    QByteArray out;
    out.reserve(field.size());
    for (qsizetype i = 0; i < field.size(); ++i) {
        if (field.at(i) == '\\' && i + 3 < field.size()) {
            const QByteArray octal = field.mid(i + 1, 3);
            bool ok = false;
            const int value = octal.toInt(&ok, 8);
            if (ok && octal.size() == 3) {
                out.append(char(value));
                i += 3;
                continue;
            }
        }
        out.append(field.at(i));
    }
    return QString::fromUtf8(out);
}

bool isUnder(const QString &path, const QString &mountPoint)
{
    if (mountPoint == QLatin1String("/"))
        return path.startsWith(QLatin1Char('/'));
    return path == mountPoint || path.startsWith(mountPoint + QLatin1Char('/'));
}

// Wrapper backends that only rename or re-root another remote. Following
// them keeps an "alias" of a Drive remote counted as Drive. Others (crypt,
// chunker, union...) change what the files look like, so Drive's own
// thumbnails would be useless; they are treated as plain network storage.
bool isTransparentWrapper(const QString &type)
{
    return type == QLatin1String("alias");
}

} // namespace

QString kindName(LocationKind kind)
{
    switch (kind) {
    case LocationKind::Local: return QStringLiteral("local");
    case LocationKind::Nas: return QStringLiteral("nas");
    case LocationKind::Drive: return QStringLiteral("drive");
    }
    return QStringLiteral("local");
}

QList<MountEntry> LocationDetector::parseMountInfo(const QByteArray &text)
{
    QList<MountEntry> mounts;
    for (const QByteArray &line : text.split('\n')) {
        const QList<QByteArray> fields = line.simplified().split(' ');
        // ID parent dev root mountpoint options [optional...] - fstype source superopts
        const qsizetype dash = fields.indexOf(QByteArray("-"));
        if (fields.size() < 7 || dash < 6 || dash + 2 >= fields.size())
            continue;
        MountEntry entry;
        entry.mountPoint = unescapeMountField(fields.at(4));
        entry.fsType = QString::fromUtf8(fields.at(dash + 1));
        entry.source = unescapeMountField(fields.at(dash + 2));
        mounts.append(entry);
    }
    return mounts;
}

QHash<QString, QString> LocationDetector::parseRcloneTypes(const QByteArray &text)
{
    // Two passes' worth of facts: each remote's type, and what a wrapper
    // points at. Then wrappers are resolved to the type underneath.
    QHash<QString, QString> types;
    QHash<QString, QString> wrapped; // remote → "other:path"
    QString section;
    for (const QByteArray &raw : text.split('\n')) {
        const QString line = QString::fromUtf8(raw).trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#')) || line.startsWith(QLatin1Char(';')))
            continue;
        if (line.startsWith(QLatin1Char('[')) && line.endsWith(QLatin1Char(']'))) {
            section = line.mid(1, line.size() - 2).trimmed();
            continue;
        }
        if (section.isEmpty())
            continue;
        const qsizetype equals = line.indexOf(QLatin1Char('='));
        if (equals <= 0)
            continue;
        const QString key = line.left(equals).trimmed();
        const QString value = line.mid(equals + 1).trimmed();
        if (key == QLatin1String("type"))
            types.insert(section, value);
        else if (key == QLatin1String("remote"))
            wrapped.insert(section, value);
    }

    QHash<QString, QString> resolved = types;
    for (auto it = types.cbegin(); it != types.cend(); ++it) {
        QString name = it.key();
        QString type = it.value();
        // Bounded: a config that aliases in a loop must not hang us.
        for (int depth = 0; depth < 8 && isTransparentWrapper(type); ++depth) {
            const QString target = wrapped.value(name);
            const qsizetype colon = target.indexOf(QLatin1Char(':'));
            if (colon <= 0)
                break;
            name = target.left(colon);
            if (!types.contains(name))
                break;
            type = types.value(name);
        }
        resolved.insert(it.key(), type);
    }
    return resolved;
}

QHash<QString, QString> LocationDetector::parseRcloneSection(const QByteArray &text, const QString &remote)
{
    QHash<QString, QString> values;
    bool inSection = false;
    for (const QByteArray &raw : text.split('\n')) {
        const QString line = QString::fromUtf8(raw).trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#')) || line.startsWith(QLatin1Char(';')))
            continue;
        if (line.startsWith(QLatin1Char('[')) && line.endsWith(QLatin1Char(']'))) {
            inSection = line.mid(1, line.size() - 2).trimmed() == remote;
            continue;
        }
        if (!inSection)
            continue;
        const qsizetype equals = line.indexOf(QLatin1Char('='));
        if (equals > 0)
            values.insert(line.left(equals).trimmed(), line.mid(equals + 1).trimmed());
    }
    return values;
}

LocationDetector LocationDetector::fromText(const QByteArray &mountInfo, const QByteArray &rcloneConf,
                                            const QByteArray &fstab)
{
    LocationDetector detector;
    const QList<MountEntry> parsed = parseMountInfo(mountInfo);
    // An automount (x-systemd.automount in fstab) shows as an autofs entry,
    // with the real mount on top of it once opened: the real one counts.
    // Not opened yet, fstab says what it will be.
    QHash<QString, MountEntry> planned;
    for (const QByteArray &raw : fstab.split('\n')) {
        const QByteArray line = raw.trimmed();
        if (line.isEmpty() || line.startsWith('#'))
            continue;
        const QList<QByteArray> fields = line.simplified().split(' ');
        if (fields.size() < 3)
            continue;
        MountEntry entry;
        entry.source = unescapeMountField(fields.at(0));
        entry.mountPoint = QDir::cleanPath(unescapeMountField(fields.at(1)));
        entry.fsType = QString::fromUtf8(fields.at(2));
        planned.insert(entry.mountPoint, entry);
    }
    QSet<QString> mountedOver;
    for (const MountEntry &m : parsed)
        if (m.fsType != QLatin1String("autofs"))
            mountedOver.insert(m.mountPoint);
    for (const MountEntry &m : parsed) {
        if (m.fsType != QLatin1String("autofs")) {
            detector.m_mounts << m;
        } else if (!mountedOver.contains(m.mountPoint)) {
            const auto it = planned.constFind(m.mountPoint);
            detector.m_mounts << (it != planned.constEnd() && it->fsType != QLatin1String("autofs") ? *it : m);
        }
    }
    // Longest mount point first, so the innermost mount wins.
    std::stable_sort(detector.m_mounts.begin(), detector.m_mounts.end(),
                     [](const MountEntry &a, const MountEntry &b) {
                         return a.mountPoint.size() > b.mountPoint.size();
                     });
    detector.m_rcloneTypes = parseRcloneTypes(rcloneConf);
    detector.m_linkCache = std::make_shared<LinkCache>();
    return detector;
}

LocationDetector LocationDetector::fromSystem()
{
    QByteArray mountInfo;
    {
        QFile file(QStringLiteral("/proc/self/mountinfo"));
        // /proc files report size 0, so read until EOF rather than by size.
        if (file.open(QIODevice::ReadOnly))
            mountInfo = file.readAll();
    }

    QString confPath = qEnvironmentVariable("RCLONE_CONFIG");
    if (confPath.isEmpty())
        confPath = QDir::homePath() + QStringLiteral("/.config/rclone/rclone.conf");
    QByteArray rcloneConf;
    {
        QFile file(confPath);
        if (file.open(QIODevice::ReadOnly))
            rcloneConf = file.readAll();
    }
    QByteArray fstab;
    {
        QFile file(QStringLiteral("/etc/fstab"));
        if (file.open(QIODevice::ReadOnly))
            fstab = file.readAll();
    }
    LocationDetector detector = fromText(mountInfo, rcloneConf, fstab);
    detector.setFollowLinks(true);
    return detector;
}


bool LocationDetector::onNetworkMount(const QString &path) const
{
    for (const MountEntry &mount : m_mounts) {
        if (!isUnder(path, mount.mountPoint))
            continue;
        // Longest first: this is the mount the path is on.
        const QString &fs = mount.fsType;
        return fs.startsWith(QLatin1String("fuse")) || fs == QLatin1String("cifs") || fs == QLatin1String("smb3")
            || fs == QLatin1String("smbfs") || fs.startsWith(QLatin1String("nfs")) || fs == QLatin1String("9p")
            || fs == QLatin1String("ceph") || fs == QLatin1String("afs") || fs == QLatin1String("davfs");
    }
    return false;
}

QString LocationDetector::followLocalLinks(const QString &input) const
{
    if (!m_followLinks || !m_linkCache || !input.startsWith(QLatin1Char('/')))
        return input;
    {
        QMutexLocker lock(&m_linkCache->mutex);
        const auto it = m_linkCache->resolved.constFind(input);
        if (it != m_linkCache->resolved.cend())
            return it.value();
    }
    QString done = QStringLiteral("/");
    QStringList rest = input.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    int hops = 0;
    while (!rest.isEmpty()) {
        if (onNetworkMount(done)) {
            // Inside a Drive/NAS mount: the rest is taken as written.
            done = QDir::cleanPath(done + QLatin1Char('/') + rest.join(QLatin1Char('/')));
            break;
        }
        const QString part = rest.takeFirst();
        if (part == QLatin1String("."))
            continue;
        if (part == QLatin1String("..")) {
            done = done == QLatin1String("/") ? done : QFileInfo(done).path();
            continue;
        }
        const QString next = done == QLatin1String("/") ? done + part : done + QLatin1Char('/') + part;
        if (onNetworkMount(next)) {
            // A network mount's own top folder is on the network too: on a
            // dead mount even lstat() of it never returns. Don't look.
            done = next;
            continue;
        }
        const QByteArray encoded = QFile::encodeName(next);
        struct stat st {};
        if (hops < 40 && ::lstat(encoded.constData(), &st) == 0 && S_ISLNK(st.st_mode)) {
            char target[4096];
            const ssize_t n = ::readlink(encoded.constData(), target, sizeof target - 1);
            if (n > 0) {
                ++hops;
                const QString to = QFile::decodeName(QByteArray(target, n));
                rest = to.split(QLatin1Char('/'), Qt::SkipEmptyParts) + rest;
                if (to.startsWith(QLatin1Char('/')))
                    done = QStringLiteral("/");
                continue; // relative targets resolve against `done`
            }
        }
        done = next;
    }
    QMutexLocker lock(&m_linkCache->mutex);
    if (m_linkCache->resolved.size() > 20000)
        m_linkCache->resolved.clear();
    m_linkCache->resolved.insert(input, done);
    return done;
}

LocationInfo LocationDetector::classify(const QString &pathOrUri) const
{
    LocationInfo info;

    // URIs first: GVfs locations omanta shows before (or without) a FUSE path.
    const QUrl url(pathOrUri);
    const QString scheme = url.scheme().toLower();
    if (!scheme.isEmpty() && scheme != QLatin1String("file") && pathOrUri.contains(QLatin1String("://"))) {
        if (scheme == QLatin1String("google-drive")) {
            info.kind = LocationKind::Drive;
            info.remote = url.host();
            info.description = QStringLiteral("Google Drive (GVfs) %1").arg(url.host());
        } else if (scheme == QLatin1String("smb") || scheme == QLatin1String("nfs")
                   || scheme == QLatin1String("sftp") || scheme == QLatin1String("ftp")
                   || scheme == QLatin1String("ftps") || scheme == QLatin1String("dav")
                   || scheme == QLatin1String("davs") || scheme == QLatin1String("afp")) {
            info.kind = LocationKind::Nas;
            info.remote = url.host();
            info.description = QStringLiteral("Network share (%1) on %2").arg(scheme, url.host());
        } else {
            info.description = QStringLiteral("Other location (%1)").arg(scheme);
        }
        return info;
    }

    const QString path = followLocalLinks(QDir::cleanPath(url.isLocalFile() ? url.toLocalFile() : pathOrUri));
    info.path = path;

    for (const MountEntry &mount : m_mounts) {
        if (!isUnder(path, mount.mountPoint))
            continue;
        info.mountPoint = mount.mountPoint;
        const QString fs = mount.fsType;

        if (fs == QLatin1String("fuse.rclone")) {
            const qsizetype colon = mount.source.indexOf(QLatin1Char(':'));
            const QString remote = colon > 0 ? mount.source.left(colon) : mount.source;
            info.remote = remote;
            info.remotePath = colon > 0 ? mount.source.mid(colon + 1) : QString();
            const QString type = m_rcloneTypes.value(remote);
            if (type == QLatin1String("drive")) {
                info.kind = LocationKind::Drive;
                info.description = QStringLiteral("Google Drive (rclone remote \"%1\")").arg(remote);
            } else {
                info.kind = LocationKind::Nas;
                info.description = type.isEmpty()
                    ? QStringLiteral("rclone remote \"%1\" (not in rclone.conf)").arg(remote)
                    : QStringLiteral("rclone remote \"%1\" (%2)").arg(remote, type);
            }
            return info;
        }

        // The test simulator (crow/tools/crow-slowfs) stands in for a NAS.
        if (fs == QLatin1String("fuse.crow-slowfs")) {
            info.kind = LocationKind::Nas;
            info.remote = QStringLiteral("crow-slowfs");
            info.description = QStringLiteral("Simulated slow storage (crow-slowfs)");
            return info;
        }

        if (fs == QLatin1String("cifs") || fs == QLatin1String("smb3")
            || fs == QLatin1String("smbfs") || fs.startsWith(QLatin1String("nfs"))
            || fs == QLatin1String("fuse.sshfs") || fs == QLatin1String("9p")
            || fs == QLatin1String("davfs")) { // crow-files: WebDAV drives (phase 8)
            info.kind = LocationKind::Nas;
            QString server = mount.source;
            if (server.startsWith(QLatin1String("//")))
                server = server.mid(2).section(QLatin1Char('/'), 0, 0);
            else if (server.contains(QLatin1String("://")))
                server = QUrl(server).host();
            else if (server.contains(QLatin1Char(':')))
                server = server.section(QLatin1Char(':'), 0, 0).section(QLatin1Char('@'), -1);
            info.remote = server;
            info.description = QStringLiteral("Network share (%1) on %2").arg(fs, server);
            return info;
        }

        if (fs == QLatin1String("fuse.gvfsd-fuse")) {
            // /run/user/1000/gvfs/smb-share:server=nas,share=photos/...
            const QString inside = path.mid(mount.mountPoint.size() + 1).section(QLatin1Char('/'), 0, 0);
            const QString backend = inside.section(QLatin1Char(':'), 0, 0);
            QString server;
            const QString params = inside.section(QLatin1Char(':'), 1);
            for (const QString &pair : params.split(QLatin1Char(','))) {
                if (pair.startsWith(QLatin1String("server=")) || pair.startsWith(QLatin1String("host=")))
                    server = pair.section(QLatin1Char('='), 1);
            }
            info.remote = server;
            if (inside.isEmpty()) {
                info.description = QStringLiteral("GVfs shares folder");
            } else if (backend == QLatin1String("google-drive")) {
                info.kind = LocationKind::Drive;
                info.description = QStringLiteral("Google Drive (GVfs)");
            } else if (backend == QLatin1String("smb-share") || backend == QLatin1String("nfs")
                       || backend == QLatin1String("sftp") || backend == QLatin1String("ftp")
                       || backend == QLatin1String("dav") || backend == QLatin1String("davs")
                       || backend == QLatin1String("afp-volume")) {
                info.kind = LocationKind::Nas;
                info.description = QStringLiteral("Network share (GVfs %1) on %2").arg(backend, server);
            } else {
                // mtp, gphoto2 and the like: slow-ish, but local devices.
                info.description = QStringLiteral("Device (GVfs %1)").arg(backend);
            }
            return info;
        }

        info.description = QStringLiteral("Local disk (%1)").arg(fs);
        return info;
    }

    info.description = QStringLiteral("Local disk");
    return info;
}

} // namespace crow
