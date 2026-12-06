#include "SidebarStatus.h"

#include "CrowPaths.h"
#include "LocationHealth.h"
#include "AppHealth.h"
#include "GithubFeature.h"

#include <QDir>

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>

namespace crow {

namespace {

constexpr int kCheckEveryMs = 30000;

bool isUnder(const QString &path, const QString &folder)
{
    return path == folder || path.startsWith(folder + QLatin1Char('/'));
}

QString number(int n)
{
    return QLocale().toString(n);
}

} // namespace

SidebarStatus &SidebarStatus::instance()
{
    static SidebarStatus *status = new SidebarStatus; // lives as long as the process
    return *status;
}

SidebarStatus::SidebarStatus()
{
    m_notify.setSingleShot(true);
    m_notify.setInterval(200);
    connect(&m_notify, &QTimer::timeout, this, &SidebarStatus::changed);
    const auto poke = [this] { m_notify.start(); };

    LocationHealth &health = locationHealth();
    connect(&health, &LocationHealth::wentOffline, this, poke);
    connect(&health, &LocationHealth::cameOnline, this, poke);
    connect(&health, &LocationHealth::checked, this, poke);

    m_checkTimer.setInterval(kCheckEveryMs);
    connect(&m_checkTimer, &QTimer::timeout, this, &SidebarStatus::checkLocations);
    m_checkTimer.start();

    // Phase 7: the GitHub folder's entry shows how the service's last look at GitHub went.
    connect(&GithubFeature::instance(), &GithubFeature::statusChanged, this, poke);
    connect(&GithubFeature::instance(), &GithubFeature::changed, this, poke);

    QDBusConnection bus = QDBusConnection::sessionBus();
    bus.connect(QString::fromLatin1(kThumbdService), QString::fromLatin1(kThumbdPath),
                QString::fromLatin1(kThumbdInterface), QStringLiteral("StatusChanged"), this,
                SLOT(onStatusChanged(QString)));
    askService();
}

const LocationDetector &SidebarStatus::detector()
{
    if (!m_detectorAge.isValid() || m_detectorAge.elapsed() > 5000) {
        m_detector = LocationDetector::fromSystem(); // /proc and ~/.config: local reads only
        m_detectorAge.restart();
    }
    return m_detector;
}

void SidebarStatus::askService()
{
    QDBusMessage call = QDBusMessage::createMethodCall(QString::fromLatin1(kThumbdService),
                                                       QString::fromLatin1(kThumbdPath),
                                                       QString::fromLatin1(kThumbdInterface), QStringLiteral("Status"));
    call.setAutoStartService(false); // not running: no progress to show
    auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(call, 5000), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *self) {
        self->deleteLater();
        const QDBusPendingReply<QString> reply = *self;
        if (!reply.isError())
            onStatusChanged(reply.value());
    });
}

void SidebarStatus::onStatusChanged(const QString &json)
{
    if (json.size() > 4 * 1024 * 1024)
        return;
    const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8());
    if (doc.isObject())
        setServiceStatus(doc.object());
}

void SidebarStatus::setServiceStatus(const QJsonObject &status)
{
    QHash<QString, Watch> watches;
    for (const QJsonValue &v : status.value(QStringLiteral("watches")).toArray()) {
        const QJsonObject o = v.toObject();
        const QString path = o.value(QStringLiteral("path")).toString();
        if (path.isEmpty())
            continue;
        Watch w;
        w.files = o.value(QStringLiteral("files")).toInt();
        w.waiting = o.value(QStringLiteral("queued")).toInt();
        w.scanning = o.value(QStringLiteral("scanning")).toBool();
        w.paused = o.value(QStringLiteral("paused")).toBool() || status.value(QStringLiteral("paused")).toBool();
        w.offline = o.value(QStringLiteral("offline")).toBool();
        watches.insert(path, w);
    }
    QSet<QString> offline;
    for (const QJsonValue &v : status.value(QStringLiteral("locations")).toArray()) {
        const QJsonObject o = v.toObject();
        if (o.value(QStringLiteral("offline")).toBool())
            offline.insert(o.value(QStringLiteral("root")).toString());
    }
    m_watches = watches;
    m_serviceOffline = offline;
    m_notify.start();
}

void SidebarStatus::checkLocations()
{
    for (auto it = m_roots.cbegin(); it != m_roots.cend(); ++it)
        locationHealth().checkIfDue(it.key(), LocationKind(it.value()), kCheckEveryMs - 1000);
}

QVariantMap SidebarStatus::info(const QString &location)
{
    QVariantMap out;
    if (!location.startsWith(QLatin1Char('/')))
        return out;
    const GithubFeature &github = GithubFeature::instance();
    if (github.enabled() && QDir::cleanPath(location) == github.root())
        return github.statusInfo();

    LocationKind kind = LocationKind::Local;
    const QString root = LocationHealth::rootOf(detector(), location, &kind);
    const bool network = kind != LocationKind::Local && !root.isEmpty();
    bool offline = false;
    QString reason;
    bool checked = false;
    if (network) {
        if (!m_roots.contains(root)) {
            m_roots.insert(root, int(kind));
            locationHealth().checkIfDue(root, kind, kCheckEveryMs - 1000); // first look now
        }
        for (const LocationHealth::Entry &e : locationHealth().entries())
            if (e.root == root) {
                offline = e.offline;
                reason = e.reason;
                checked = e.offline || (!e.probing && e.lastProbeMs > 0);
            }
        if (m_serviceOffline.contains(root))
            offline = true;
    }

    // The watched folder this entry is (or is inside).
    const Watch *watch = nullptr;
    for (auto it = m_watches.cbegin(); it != m_watches.cend(); ++it)
        if (isUnder(location, it.key()))
            watch = &it.value();

    const QString name = QFileInfo(location).fileName();
    const QString where = kind == LocationKind::Drive ? tr("Google Drive") : tr("the NAS");
    QString level, badge;
    QStringList tips;
    if (offline) {
        level = QStringLiteral("offline");
        badge = tr("offline");
        tips << (reason.isEmpty() ? tr("Can't reach %1 right now.").arg(where)
                                  : tr("Can't reach %1 right now (%2).").arg(where, reason));
        tips << tr("Folders there show what they held when last reached, with their thumbnails.");
    } else if (network && checked) {
        level = QStringLiteral("ok");
        badge = QStringLiteral("•");
        tips << tr("On %1, reachable.").arg(where);
    }
    if (watch) {
        const int ready = std::max(0, watch->files - watch->waiting);
        if (watch->scanning) {
            tips << tr("Thumbnails: looking for new pictures…");
            if (!offline) {
                level = QStringLiteral("busy");
                badge = QStringLiteral("…");
            }
        } else if (watch->waiting > 0 && watch->files > 0) {
            tips << tr("Thumbnails: %1 of %2 ready, %3 waiting%4.")
                        .arg(number(ready), number(watch->files), number(watch->waiting),
                             watch->paused ? tr(" (paused)") : QString());
            if (!offline) {
                level = QStringLiteral("busy");
                badge = QStringLiteral("%1%").arg(std::min(99, ready * 100 / watch->files));
            }
        } else if (watch->files > 0) {
            tips << tr("Thumbnails: all %1 ready.").arg(number(watch->files));
        }
    }
    out.insert(QStringLiteral("network"), network);
    out.insert(QStringLiteral("offline"), offline);
    out.insert(QStringLiteral("watched"), watch != nullptr);
    out.insert(QStringLiteral("level"), level);
    out.insert(QStringLiteral("badge"), badge);
    out.insert(QStringLiteral("tooltip"), name.isEmpty() ? tips.join(QLatin1Char('\n'))
                                                         : name + QLatin1Char('\n') + tips.join(QLatin1Char('\n')));
    if (tips.isEmpty())
        out.insert(QStringLiteral("tooltip"), QString());
    return out;
}

} // namespace crow

#include "moc_SidebarStatus.cpp" // own object file: using one class never pulls in the others
