#pragma once

// crow-files: is each network location reachable? (spec: "NAS shares": "If
// the NAS goes offline, mark its folders unavailable and keep showing cached
// thumbnails instead of hanging.")
//
// A location is one share or mount: a GVfs share folder, a CIFS/NFS mount,
// an rclone mount. Checking it means looking at its top folder, which on a
// dead NAS can block forever and can't be interrupted. So each check runs on
// a throwaway thread and is given a few seconds: no answer means offline. A
// check still stuck from before is never duplicated; it reports back
// whenever (if ever) the location answers.
//
// Used by crow-thumbd and by the window (each on its main thread); never
// blocks it.

#include "LocationDetector.h"

#include <QHash>
#include <QObject>
#include <QTimer>

#include <memory>

namespace crow {

class LocationHealth : public QObject
{
    Q_OBJECT

public:
    struct Options
    {
        int probeTimeoutMs = 5000; // no answer within this = offline
        int recheckMs = 30000;     // how often an offline location is tried again
        int minProbeGapMs = 10000; // trouble reports closer together than this share one check
    };
    struct Entry
    {
        QString root;
        LocationKind kind = LocationKind::Nas;
        bool offline = false;
        bool probing = false;
        QString reason;
        qint64 since = 0;     // when it went offline (secs)
        qint64 lastProbeMs = 0;
        quint64 probeId = 0;
    };

    explicit LocationHealth(Options options, QObject *parent = nullptr);
    ~LocationHealth() override;

    // The location a path is on ("" for local disks, which aren't tracked).
    static QString rootOf(const LocationDetector &detector, const QString &path, LocationKind *kind = nullptr);

    bool isOffline(const QString &root) const;
    // Something went wrong there (an error, a job taking too long): check it,
    // unless it was checked very recently or a check is already running.
    void reportTrouble(const QString &root, LocationKind kind, const QString &why);
    // Check now regardless of the gap (still never two at once).
    void probe(const QString &root, LocationKind kind);
    // Routine check of a location in use, if the last one was at least
    // `intervalMs` ago (so the top bar can warn even when nothing is busy).
    void checkIfDue(const QString &root, LocationKind kind, int intervalMs);

    QList<Entry> entries() const { return m_entries.values(); }

Q_SIGNALS:
    void wentOffline(const QString &root, const QString &reason);
    void cameOnline(const QString &root);
    void checked(const QString &root); // a check finished (either way)

private:
    struct Link; // lets a late probe thread find us, or find we're gone
    void onResult(const QString &root, quint64 id, bool ok, const QString &reason);
    void onTimeout(const QString &root, quint64 id);
    void setOffline(Entry &entry, const QString &reason);

    Options m_options;
    std::shared_ptr<Link> m_link;
    QHash<QString, Entry> m_entries;
    QTimer m_recheck;
    quint64 m_nextId = 1;
};

} // namespace crow
