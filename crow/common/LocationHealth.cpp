#include "LocationHealth.h"

#include <QDateTime>
#include <QFile>
#include <QLoggingCategory>
#include <QMutex>

#include <cerrno>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>
#include <thread>

Q_LOGGING_CATEGORY(lcHealth, "crow.health", QtInfoMsg)

namespace crow {

struct LocationHealth::Link
{
    QMutex mutex;
    LocationHealth *owner = nullptr;
};

LocationHealth::LocationHealth(Options options, QObject *parent)
    : QObject(parent)
    , m_options(options)
    , m_link(std::make_shared<Link>())
{
    m_link->owner = this;
    m_recheck.setInterval(m_options.recheckMs);
    connect(&m_recheck, &QTimer::timeout, this, [this] {
        for (Entry &e : m_entries)
            if (e.offline && !e.probing)
                probe(e.root, e.kind);
    });
    m_recheck.start();
}

LocationHealth::~LocationHealth()
{
    // Probe threads still stuck on a dead mount will find no one to tell.
    QMutexLocker lock(&m_link->mutex);
    m_link->owner = nullptr;
}

QString LocationHealth::rootOf(const LocationDetector &detector, const QString &path, LocationKind *kind)
{
    const LocationInfo info = detector.classify(path);
    if (kind)
        *kind = info.kind;
    if (info.kind == LocationKind::Local || info.mountPoint.isEmpty())
        return {};
    // GVfs puts every share under one mount: the share's own folder is the root.
    const MountEntry *mount = nullptr;
    for (const MountEntry &m : detector.mounts())
        if (m.mountPoint == info.mountPoint)
            mount = &m;
    if (mount && mount->fsType == QLatin1String("fuse.gvfsd-fuse")) {
        const QString inside = info.path.mid(info.mountPoint.size() + 1).section(QLatin1Char('/'), 0, 0);
        return inside.isEmpty() ? QString() : info.mountPoint + QLatin1Char('/') + inside;
    }
    return info.mountPoint;
}

bool LocationHealth::isOffline(const QString &root) const
{
    if (root.isEmpty())
        return false;
    const auto it = m_entries.constFind(root);
    return it != m_entries.cend() && it->offline;
}

void LocationHealth::reportTrouble(const QString &root, LocationKind kind, const QString &why)
{
    if (root.isEmpty())
        return;
    Entry &e = m_entries[root];
    e.root = root;
    e.kind = kind;
    if (e.probing || e.offline)
        return; // already being checked, or already known to be down
    if (QDateTime::currentMSecsSinceEpoch() - e.lastProbeMs < m_options.minProbeGapMs)
        return;
    qCInfo(lcHealth).noquote() << "checking" << root << "because" << why;
    probe(root, kind);
}

void LocationHealth::checkIfDue(const QString &root, LocationKind kind, int intervalMs)
{
    if (root.isEmpty())
        return;
    const auto it = m_entries.constFind(root);
    if (it != m_entries.cend() && (it->probing || it->offline
                                   || QDateTime::currentMSecsSinceEpoch() - it->lastProbeMs < intervalMs))
        return; // offline ones have their own, faster re-check
    probe(root, kind);
}

void LocationHealth::probe(const QString &root, LocationKind kind)
{
    if (root.isEmpty())
        return;
    Entry &e = m_entries[root];
    e.root = root;
    e.kind = kind;
    if (e.probing)
        return; // never more than one thread per location
    e.probing = true;
    e.lastProbeMs = QDateTime::currentMSecsSinceEpoch();
    const quint64 id = e.probeId = m_nextId++;

    std::thread([link = m_link, root, id] {
        // Look at the top folder and its first entry: the same calls a
        // listing makes, and what blocks first when the far end is gone.
        bool ok = false;
        QString reason;
        const QByteArray path = QFile::encodeName(root);
        struct stat st {};
        if (::stat(path.constData(), &st) != 0) {
            reason = QString::fromLocal8Bit(std::strerror(errno));
        } else if (DIR *dir = ::opendir(path.constData())) {
            errno = 0;
            ::readdir(dir);
            if (errno != 0)
                reason = QString::fromLocal8Bit(std::strerror(errno));
            else
                ok = true;
            ::closedir(dir);
        } else {
            reason = QString::fromLocal8Bit(std::strerror(errno));
        }
        QMutexLocker lock(&link->mutex);
        if (LocationHealth *owner = link->owner)
            QMetaObject::invokeMethod(owner, [owner, root, id, ok, reason] { owner->onResult(root, id, ok, reason); },
                                      Qt::QueuedConnection);
    }).detach();

    QTimer::singleShot(m_options.probeTimeoutMs, this, [this, root, id] { onTimeout(root, id); });
}

void LocationHealth::onTimeout(const QString &root, quint64 id)
{
    auto it = m_entries.find(root);
    if (it == m_entries.end() || !it->probing || it->probeId != id)
        return;
    // The thread is still stuck: leave it (and `probing`) be; it reports
    // back if the location ever answers.
    setOffline(*it, QStringLiteral("not responding (no answer within %1 s)").arg(m_options.probeTimeoutMs / 1000.0));
    Q_EMIT checked(root);
}

void LocationHealth::onResult(const QString &root, quint64 id, bool ok, const QString &reason)
{
    auto it = m_entries.find(root);
    if (it == m_entries.end() || it->probeId != id)
        return;
    it->probing = false;
    Q_EMIT checked(root);
    if (ok) {
        if (it->offline) {
            it->offline = false;
            it->reason.clear();
            it->since = 0;
            qCInfo(lcHealth).noquote() << root << "is back online";
            Q_EMIT cameOnline(root);
        }
        return;
    }
    setOffline(*it, reason);
}

void LocationHealth::setOffline(Entry &entry, const QString &reason)
{
    const bool was = entry.offline;
    entry.reason = reason;
    if (was)
        return;
    entry.offline = true;
    entry.since = QDateTime::currentSecsSinceEpoch();
    qCWarning(lcHealth).noquote() << entry.root << "is offline:" << reason;
    Q_EMIT wentOffline(entry.root, reason);
}

} // namespace crow
