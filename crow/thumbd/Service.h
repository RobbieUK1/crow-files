#pragma once

// crow-files: crow-thumbd's brain. Owns the queue, the worker pools, the
// index and the watched folders. Everything here runs on the main thread
// and never touches storage directly: listing and decoding happen on pools,
// and their results come back as queued calls.

#include "Crawler.h"
#include "Index.h"
#include "JobQueue.h"
#include "LocationDetector.h"
#include "LocationHealth.h"
#include "LocationsConfig.h"
#include "Renderer.h"

#include <QFileSystemWatcher>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QThreadPool>
#include <QTimer>

#include <array>
#include <atomic>
#include <memory>

namespace crow {

class Service : public QObject
{
    Q_OBJECT

public:
    struct Options
    {
        QString configPath;
        QString indexPath;
        // Tests turn these down so they run in milliseconds.
        int flushIntervalMs = 1000;
        int pollCheckMs = 30000;
        int dirChangeDebounceMs = 2000;
        int detectorRefreshMs = 30000;
        int driveChangesMs = 60000; // how often to ask Drive what changed
        // Network locations: a check gets this long to answer before the
        // location counts as offline; offline ones are re-checked this often;
        // a job running longer than stuckMs triggers a check.
        int probeTimeoutMs = 5000;
        int recheckMs = 30000;
        int stuckMs = 30000;
        int watchdogMs = 5000;
        int healthCheckMs = 60000; // routine check of watched network locations
    };

    explicit Service(Options options, QObject *parent = nullptr);
    ~Service() override;

    void start();
    // Stops crawls, waits up to `ms` for running jobs. False if some are
    // still stuck (on a hung mount); the caller should then exit hard.
    bool shutdown(int ms);

    // --- what the D-Bus interface calls ---------------------------------
    // A window (client) shows `visible` files from `folder` at `size` px.
    // Replaces what that client asked for before.
    void prioritise(const QString &client, const QStringList &visible, const QString &folder, int size);
    void forgetClient(const QString &client);
    void setPaused(bool paused);
    bool paused() const { return m_userPaused || m_config.paused; }
    void scanNow();
    QJsonObject status() const;

    bool idle() const;
    const LocationsConfig &config() const { return m_config; }
    QString configError() const { return m_configError; }
    // For tests and diagnostics.
    void setDetector(const LocationDetector &detector) { m_detector = detector; m_fixedDetector = true; }

Q_SIGNALS:
    void thumbnailReady(const QString &path, int size);
    // No thumbnail this time (can't be made, skipped, gone, or its location
    // is offline): a window waiting for it shows the file's icon.
    void thumbnailUnavailable(const QString &path);
    void statusChanged();
    void becameIdle();
    void configLoaded();

private:
    void repairCacheOnce();
    struct Client
    {
        QStringList visible;
        QString folder;
        int bucket = 128;
        std::shared_ptr<std::atomic<bool>> folderCrawl;
    };
    struct WatchState
    {
        LocationKind kind = LocationKind::Local;
        bool crawling = false;
        std::shared_ptr<std::atomic<bool>> cancel;
        qint64 lastScan = 0;
        int files = 0;
        QString error;
    };

    void loadConfig();
    void applyConfig(const LocationsConfig &config);
    void pump();
    void launch(const Job &job);
    void onRendered(const RenderResult &result, LocationKind kind, Priority priority);

    // verify = ignore the index and check every file against the cache.
    void crawlWatch(const QString &watchPath, bool verify);
    // partial = a re-read of one changed folder inside a watch, not the
    // watch's full scan.
    void crawlFolder(const QString &folder, bool recursive, Priority priority, const QList<int> &buckets,
                     const QString &watchPath, const std::shared_ptr<std::atomic<bool>> &cancel,
                     bool useIndex, bool partial);
    void onBatch(const QList<FoundFile> &files, Priority priority, const QList<int> &buckets,
                 bool useIndex, const std::shared_ptr<std::atomic<bool>> &cancel);
    void onCrawlDone(const CrawlResult &result, const QString &watchPath, bool partial);
    void checkPolls();
    void checkDriveChanges();
    void onDirectoryChanged(const QString &dir);
    void processChangedDirs();
    void watchLocalFolders(const QStringList &folders);
    void unwatchUnder(const QString &folder);

    const WatchedFolder *watchFor(const QString &path) const;
    Priority watchPriority(const WatchedFolder &watch) const;
    bool wantedByClient(const QString &path) const;
    void demoteOrDrop(const QString &path);
    LocationKind kindOf(const QString &path) const;
    void refreshDetector();
    QString rootOf(const QString &path, LocationKind *kind = nullptr) const;
    void onWentOffline(const QString &root);
    void onCameOnline(const QString &root);
    void watchdog();
    quint64 beginActivity(const QString &path);
    void endActivity(quint64 id);
    void scheduleStatus();
    void checkIdle();

    Options m_options;
    LocationsConfig m_config;
    QString m_configError;
    bool m_userPaused = false;
    LocationDetector m_detector;
    bool m_fixedDetector = false;

    JobQueue m_queue;
    std::unique_ptr<Index> m_index;
    std::array<QThreadPool *, 3> m_pools {};
    QThreadPool *m_crawlPool = nullptr;
    std::array<int, 3> m_running {};
    int m_backgroundRunning = 0;
    int m_crawlsRunning = 0;
    QHash<QString, QList<int>> m_runningPaths; // path → extra sizes asked for meanwhile
    QHash<QString, Client> m_clients;
    QHash<QString, WatchState> m_watchState; // by watch path
    std::shared_ptr<std::atomic<bool>> m_shutdown = std::make_shared<std::atomic<bool>>(false);

    QFileSystemWatcher m_configWatcher;
    QFileSystemWatcher m_dirWatcher;
    QTimer m_flushTimer, m_pollTimer, m_statusTimer, m_dirDebounce, m_detectorTimer, m_driveChangesTimer;
    QSet<QString> m_driveChangesRunning; // remotes with a changes check in flight
    LocationHealth *m_health = nullptr;
    QTimer m_watchdogTimer;
    struct Activity { QString root; LocationKind kind; qint64 startedMs; };
    QHash<quint64, Activity> m_activities; // running jobs and crawls on network storage
    QHash<QString, quint64> m_jobActivity; // running job path → activity
    quint64 m_nextActivity = 1;
    QSet<QString> m_changedDirs;
    bool m_wasIdle = true;

    struct Counters { qint64 made = 0, cached = 0, failed = 0, errors = 0, skipped = 0; } m_counters;
    QHash<QString, qint64> m_madeFrom;
    QSet<QString> m_driveRemotes; // rclone Drive remotes used so far, for status // source → count, for files made this session
};

} // namespace crow
