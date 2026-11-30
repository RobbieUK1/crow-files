#pragma once

// crow-files: the sidebar's indicators (spec: "Sidebar indicators":
// reachability for NAS and Drive entries, and cache progress for watched
// folders).
//
// For each sidebar location it answers: is it on Drive/NAS, can it be
// reached, and, if crow-thumbd watches it, how far its thumbnails are.
//   - Reachability comes from the window's LocationHealth (shared with the
//     folder views), which checks each Drive/NAS location shown in the
//     sidebar every 30 s on a throwaway thread; crow-thumbd's own view of
//     offline locations counts too.
//   - Progress comes from crow-thumbd's status (asked once, then its
//     StatusChanged signal). The service is never started just for this.
// Nothing here touches the disk on the window's thread.

#include "LocationDetector.h"

#include <QElapsedTimer>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QTimer>
#include <QVariantMap>

namespace crow {

class SidebarStatus : public QObject
{
    Q_OBJECT

public:
    static SidebarStatus &instance();

    // { network, offline, watched, level ("offline" / "busy" / "ok" / ""),
    //   badge (short text for the row, "" for none), tooltip }
    QVariantMap info(const QString &location);

    // For tests: take a crow-thumbd status as if it had just arrived.
    void setServiceStatus(const QJsonObject &status);

Q_SIGNALS:
    void changed();

private Q_SLOTS:
    void onStatusChanged(const QString &json);

private:
    SidebarStatus();
    void askService();
    void checkLocations();
    const LocationDetector &detector();

    struct Watch
    {
        int files = 0;
        int waiting = 0;
        bool scanning = false;
        bool paused = false;
        bool offline = false;
    };
    QHash<QString, Watch> m_watches;   // by path
    QSet<QString> m_serviceOffline;    // roots crow-thumbd finds offline
    QHash<QString, int> m_roots;       // Drive/NAS roots shown, and their kind
    QTimer m_checkTimer;
    QTimer m_notify;                   // coalesces changed()
    LocationDetector m_detector;
    QElapsedTimer m_detectorAge;
};

} // namespace crow
