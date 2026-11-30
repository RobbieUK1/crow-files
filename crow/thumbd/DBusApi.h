#pragma once

// crow-files: crow-thumbd's session-bus interface.
//
//   Prioritise(as visible, s folder, i size)  a window's on-screen files
//   Forget()                                   that window closed
//   SetPaused(b) / ScanNow()
//   Status() -> s                              JSON (see Service::status)
//   signal Ready(s path, i size)               a thumbnail is in the cache
//   signal Unavailable(s path)                 none this time: show the icon
//   signal StatusChanged(s json)
//
// Each caller is tracked by its bus name, so a window that crashes without
// calling Forget() is forgotten when it drops off the bus.

#include <QDBusContext>
#include <QDBusServiceWatcher>
#include <QObject>

namespace crow {

class Service;

class DBusApi : public QObject, protected QDBusContext
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "io.github.RobbieUK1.CrowFiles.Thumbd")

public:
    explicit DBusApi(Service *service, QObject *parent = nullptr);

public Q_SLOTS:
    Q_SCRIPTABLE void Prioritise(const QStringList &visible, const QString &folder, int size);
    Q_SCRIPTABLE void Forget();
    Q_SCRIPTABLE void SetPaused(bool paused);
    Q_SCRIPTABLE void ScanNow();
    Q_SCRIPTABLE QString Status();

Q_SIGNALS:
    Q_SCRIPTABLE void Ready(const QString &path, int size);
    Q_SCRIPTABLE void Unavailable(const QString &path);
    Q_SCRIPTABLE void StatusChanged(const QString &json);

private:
    QString caller() const;

    Service *m_service;
    QDBusServiceWatcher m_watcher;
};

} // namespace crow
