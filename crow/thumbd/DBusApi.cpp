#include "DBusApi.h"

#include "Service.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QJsonDocument>

namespace crow {

DBusApi::DBusApi(Service *service, QObject *parent)
    : QObject(parent)
    , m_service(service)
{
    m_watcher.setConnection(QDBusConnection::sessionBus());
    m_watcher.setWatchMode(QDBusServiceWatcher::WatchForUnregistration);
    connect(&m_watcher, &QDBusServiceWatcher::serviceUnregistered, this, [this](const QString &name) {
        m_watcher.removeWatchedService(name);
        m_service->forgetClient(name);
    });
    connect(service, &Service::thumbnailReady, this, &DBusApi::Ready);
    connect(service, &Service::thumbnailUnavailable, this, &DBusApi::Unavailable);
    connect(service, &Service::statusChanged, this, [this] {
        Q_EMIT StatusChanged(QString::fromUtf8(QJsonDocument(m_service->status()).toJson(QJsonDocument::Compact)));
    });
}

QString DBusApi::caller() const
{
    return calledFromDBus() ? message().service() : QStringLiteral("local");
}

void DBusApi::Prioritise(const QStringList &visible, const QString &folder, int size)
{
    const QString who = caller();
    if (calledFromDBus() && !m_watcher.watchedServices().contains(who))
        m_watcher.addWatchedService(who);
    m_service->prioritise(who, visible, folder, size);
}

void DBusApi::Forget()
{
    const QString who = caller();
    m_watcher.removeWatchedService(who);
    m_service->forgetClient(who);
}

void DBusApi::SetPaused(bool paused)
{
    m_service->setPaused(paused);
}

void DBusApi::ScanNow()
{
    m_service->scanNow();
}

QString DBusApi::Status()
{
    return QString::fromUtf8(QJsonDocument(m_service->status()).toJson(QJsonDocument::Compact));
}

} // namespace crow
