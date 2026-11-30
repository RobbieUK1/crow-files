#include "Service.h"

#include "CacheRepair.h"
#include "CrowPaths.h"
#include "DriveSource.h"
#include "EmbeddedPreview.h"
#include "ThumbnailProvider.h" // omanta's ThumbnailCache::bucketFor

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QLoggingCategory>
#include <QStandardPaths>

Q_LOGGING_CATEGORY(lcThumbd, "crow.thumbd", QtInfoMsg)

namespace crow {

namespace {

constexpr LocationKind kKinds[] = { LocationKind::Local, LocationKind::Nas, LocationKind::Drive };
constexpr int kMaxLocalWatches = 8192;

qint64 nowSecs() { return QDateTime::currentSecsSinceEpoch(); }

QString parentOf(const QString &path)
{
    const qsizetype slash = path.lastIndexOf(QLatin1Char('/'));
    return slash <= 0 ? QStringLiteral("/") : path.left(slash);
}

bool isUnderOrSame(const QString &path, const QString &folder)
{
    return path == folder || path.startsWith(folder.endsWith(QLatin1Char('/')) ? folder : folder + QLatin1Char('/'));
}

QString priorityName(Priority p)
{
    switch (p) {
    case Priority::Visible: return QStringLiteral("visible");
    case Priority::OpenFolder: return QStringLiteral("open_folder");
    case Priority::Watched: return QStringLiteral("watched");
    case Priority::Background: return QStringLiteral("background");
    }
    return {};
}

} // namespace

Service::Service(Options options, QObject *parent)
    : QObject(parent)
    , m_options(std::move(options))
    , m_config(LocationsConfig::defaults())
{
    if (m_options.configPath.isEmpty())
        m_options.configPath = locationsConfigPath();
    if (m_options.indexPath.isEmpty())
        m_options.indexPath = indexPath();
}

Service::~Service()
{
    const bool clean = shutdown(3000);
    if (clean) {
        for (QThreadPool *pool : m_pools)
            delete pool;
        delete m_crawlPool;
    }
    // Otherwise a worker is stuck on a hung mount. A QThreadPool's
    // destructor would wait for it forever, so the pools are left for the
    // process exit to clean up (main() exits hard in that case).
}

// Thumbnails saved before ThumbnailCache::savePng was fixed are invisible
// to GNOME Files; re-save them once. A marker beside the index records it.
void Service::repairCacheOnce()
{
    if (m_options.indexPath.isEmpty())
        return;
    const QString marker = QFileInfo(m_options.indexPath).absolutePath() + QStringLiteral("/png-text-repaired");
    if (QFileInfo::exists(marker))
        return;
    const QString root = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation)
                         + QStringLiteral("/thumbnails");
    m_crawlPool->start([root, marker] {
        const CacheRepairResult r = repairPngText(root);
        qCInfo(lcThumbd).noquote() << QStringLiteral("thumbnail cache repair: %1 checked, %2 re-saved for GNOME Files, %3 failed")
                                          .arg(r.checked).arg(r.repaired).arg(r.failed);
        if (r.failed == 0) {
            QFile file(marker);
            if (file.open(QIODevice::WriteOnly))
                file.write("1\n");
        }
    });
}

void Service::start()
{
    initEmbeddedPreviews(); // before any worker touches exiv2
    m_index = std::make_unique<Index>(m_options.indexPath);
    if (!m_index->isOpen())
        qCWarning(lcThumbd) << "index unavailable, continuing without it:" << m_index->errorString();

    for (LocationKind kind : kKinds) {
        auto *pool = new QThreadPool;
        pool->setObjectName(QStringLiteral("thumbs-%1").arg(kindName(kind)));
        m_pools[size_t(kind)] = pool;
    }
    m_crawlPool = new QThreadPool;
    m_crawlPool->setObjectName(QStringLiteral("crawl"));
    // Room for a couple of crawls stuck on a dead share without blocking the rest.
    m_crawlPool->setMaxThreadCount(4);
    repairCacheOnce();

    m_health = new LocationHealth({ m_options.probeTimeoutMs, m_options.recheckMs, qMin(10000, m_options.stuckMs) }, this);
    connect(m_health, &LocationHealth::wentOffline, this, &Service::onWentOffline);
    connect(m_health, &LocationHealth::cameOnline, this, &Service::onCameOnline);
    m_watchdogTimer.setInterval(m_options.watchdogMs);
    connect(&m_watchdogTimer, &QTimer::timeout, this, &Service::watchdog);
    m_watchdogTimer.start();

    if (!m_fixedDetector)
        m_detector = LocationDetector::fromSystem();

    m_flushTimer.setInterval(m_options.flushIntervalMs);
    connect(&m_flushTimer, &QTimer::timeout, this, [this] { m_index->flush(); });
    m_flushTimer.start();

    m_pollTimer.setInterval(m_options.pollCheckMs);
    connect(&m_pollTimer, &QTimer::timeout, this, &Service::checkPolls);
    m_pollTimer.start();

    m_statusTimer.setSingleShot(true);
    m_statusTimer.setInterval(250);
    connect(&m_statusTimer, &QTimer::timeout, this, &Service::statusChanged);

    m_dirDebounce.setSingleShot(true);
    m_dirDebounce.setInterval(m_options.dirChangeDebounceMs);
    connect(&m_dirDebounce, &QTimer::timeout, this, &Service::processChangedDirs);
    connect(&m_dirWatcher, &QFileSystemWatcher::directoryChanged, this, &Service::onDirectoryChanged);

    m_driveChangesTimer.setInterval(m_options.driveChangesMs);
    connect(&m_driveChangesTimer, &QTimer::timeout, this, &Service::checkDriveChanges);
    m_driveChangesTimer.start();

    m_detectorTimer.setInterval(m_options.detectorRefreshMs);
    connect(&m_detectorTimer, &QTimer::timeout, this, &Service::refreshDetector);
    m_detectorTimer.start();

    // Editors often save by replacing the file, which drops a watch on the
    // file itself; watching the folder too catches that.
    auto *configDebounce = new QTimer(this);
    configDebounce->setSingleShot(true);
    configDebounce->setInterval(300);
    connect(configDebounce, &QTimer::timeout, this, &Service::loadConfig);
    connect(&m_configWatcher, &QFileSystemWatcher::fileChanged, configDebounce, qOverload<>(&QTimer::start));
    connect(&m_configWatcher, &QFileSystemWatcher::directoryChanged, configDebounce, qOverload<>(&QTimer::start));

    loadConfig();
}

bool Service::shutdown(int ms)
{
    *m_shutdown = true;
    for (auto &ws : m_watchState)
        if (ws.cancel)
            *ws.cancel = true;
    for (auto &client : m_clients)
        if (client.folderCrawl)
            *client.folderCrawl = true;
    m_flushTimer.stop();
    m_pollTimer.stop();
    m_detectorTimer.stop();
    m_driveChangesTimer.stop();
    m_watchdogTimer.stop();
    m_dirDebounce.stop();
    m_queue.clear();

    bool clean = true;
    for (QThreadPool *pool : m_pools)
        if (pool)
            clean = pool->waitForDone(ms) && clean;
    if (m_crawlPool)
        clean = m_crawlPool->waitForDone(ms) && clean;
    if (m_index)
        m_index->flush();
    return clean;
}

// --- configuration -------------------------------------------------------

void Service::loadConfig()
{
    const QString path = m_options.configPath;
    QDir().mkpath(QFileInfo(path).absolutePath());
    if (!QFileInfo::exists(path)) {
        QFile out(path);
        if (out.open(QIODevice::WriteOnly))
            out.write(LocationsConfig::templateText());
    }

    QByteArray text;
    {
        QFile in(path);
        if (in.open(QIODevice::ReadOnly))
            text = in.readAll();
    }

    // Re-arm the watches (a replaced file loses its watch).
    if (!m_configWatcher.files().contains(path) && QFileInfo::exists(path))
        m_configWatcher.addPath(path);
    const QString dir = QFileInfo(path).absolutePath();
    if (!m_configWatcher.directories().contains(dir))
        m_configWatcher.addPath(dir);

    LocationsConfig parsed;
    QString error;
    if (!LocationsConfig::parse(text, &parsed, &error)) {
        if (error != m_configError)
            qCWarning(lcThumbd).noquote() << path << error << "(keeping the last good settings)";
        m_configError = error;
        scheduleStatus();
        Q_EMIT configLoaded();
        return;
    }
    m_configError.clear();
    applyConfig(parsed);
    Q_EMIT configLoaded();
}

void Service::applyConfig(const LocationsConfig &config)
{
    const LocationsConfig old = m_config;

    // Watches that went away (or were paused): stop and forget their work.
    for (auto it = m_watchState.begin(); it != m_watchState.end();) {
        const QString path = it.key();
        const auto stillThere = std::find_if(config.watches.cbegin(), config.watches.cend(),
                                             [&](const WatchedFolder &w) { return w.path == path && !w.paused; });
        if (stillThere == config.watches.cend()) {
            if (it->cancel)
                *it->cancel = true;
            // Files a window still shows are asked for again by that window.
            m_queue.removeUnder(path);
            unwatchUnder(path);
            it = m_watchState.erase(it);
        } else {
            ++it;
        }
    }

    for (LocationKind kind : kKinds) {
        const LocationPolicy &policy = config.policy(kind);
        m_pools[size_t(kind)]->setMaxThreadCount(policy.parallelJobs);
        if (policy.maxDecodeBytes != old.policy(kind).maxDecodeBytes && m_index)
            m_index->clearSkipped();
    }

    const bool sizesChanged = config.sizes != old.sizes;
    const bool wasPaused = paused();
    m_config = config;

    for (const WatchedFolder &watch : std::as_const(m_config.watches)) {
        if (watch.paused)
            continue;
        const bool isNew = !m_watchState.contains(watch.path);
        WatchState &ws = m_watchState[watch.path];
        ws.kind = kindOf(watch.path);
        if (isNew) {
            ws.lastScan = m_index->lastScan(watch.path);
            ws.files = m_index->scannedFiles(watch.path);
        }
        if (isNew || sizesChanged || (wasPaused && !paused()))
            crawlWatch(watch.path, false);
    }
    if (paused() && !wasPaused)
        setPaused(m_userPaused); // cancels crawls

    pump();
    scheduleStatus();
}

// --- scheduling ----------------------------------------------------------

void Service::pump()
{
    if (*m_shutdown)
        return;
    const Priority worst = paused() ? Priority::OpenFolder : Priority::Watched;
    for (LocationKind kind : kKinds) {
        const int limit = m_config.policy(kind).parallelJobs;
        while (m_running[size_t(kind)] < limit) {
            std::optional<Job> job = m_queue.take(kind, worst);
            // Whole-location crawls trickle: one job at a time, in total.
            if (!job && !paused() && m_backgroundRunning == 0)
                job = m_queue.take(kind, Priority::Background);
            if (!job)
                break;
            if (kind != LocationKind::Local && m_health->isOffline(rootOf(job->path)))
                continue; // offline: dropped; rescanned when it's back
            if (m_runningPaths.contains(job->path)) {
                // Already being made: remember any extra sizes for after.
                QList<int> &extra = m_runningPaths[job->path];
                for (int b : job->buckets)
                    if (!extra.contains(b))
                        extra.append(b);
                continue;
            }
            launch(*job);
        }
    }
    checkIdle();
}

void Service::launch(const Job &job)
{
    const LocationKind kind = job.kind;
    ++m_running[size_t(kind)];
    if (job.priority == Priority::Background)
        ++m_backgroundRunning;
    m_runningPaths.insert(job.path, {});
    if (kind != LocationKind::Local)
        m_jobActivity.insert(job.path, beginActivity(job.path));

    RenderRequest request { job.path, kind, job.buckets, m_config.policy(kind).maxDecodeBytes, {}, {} };
    if (kind == LocationKind::Drive) {
        // rclone mounts map to a remote and a path in it; Drive's own
        // thumbnails can then be used (GVfs Google Drive can't, yet).
        const LocationInfo where = m_detector.classify(job.path);
        if (!where.mountPoint.isEmpty() && !where.remote.isEmpty()
            && job.path.startsWith(where.mountPoint + QLatin1Char('/'))) {
            request.driveRemote = where.remote;
            QString inside = job.path.mid(where.mountPoint.size() + 1);
            if (!where.remotePath.isEmpty())
                inside = where.remotePath + QLatin1Char('/') + inside;
            request.drivePath = inside;
            m_driveRemotes.insert(where.remote);
        }
    }
    const Priority priority = job.priority;
    m_pools[size_t(kind)]->start([this, request, kind, priority] {
        const RenderResult result = render(request);
        QMetaObject::invokeMethod(this, [this, result, kind, priority] { onRendered(result, kind, priority); },
                                  Qt::QueuedConnection);
    });
}

void Service::onRendered(const RenderResult &result, LocationKind kind, Priority priority)
{
    --m_running[size_t(kind)];
    if (priority == Priority::Background)
        --m_backgroundRunning;
    const QList<int> extra = m_runningPaths.take(result.path);
    if (auto it = m_jobActivity.find(result.path); it != m_jobActivity.end()) {
        endActivity(it.value());
        m_jobActivity.erase(it);
    }
    if (kind != LocationKind::Local
        && (result.outcome == RenderResult::Outcome::Error || result.outcome == RenderResult::Outcome::Gone)) {
        LocationKind k;
        const QString root = rootOf(result.path, &k);
        m_health->reportTrouble(root, k, QStringLiteral("%1: %2").arg(outcomeName(result.outcome), result.detail));
    }

    using O = RenderResult::Outcome;
    switch (result.outcome) {
    case O::Made:
        ++m_counters.made;
        ++m_madeFrom[result.source];
        m_index->recordDone(result.path, result.mtimeMs, result.size, result.buckets);
        break;
    case O::Cached:
        ++m_counters.cached;
        m_index->recordDone(result.path, result.mtimeMs, result.size, result.buckets);
        break;
    case O::Failed:
        ++m_counters.failed;
        m_index->recordFailure(result.path, result.mtimeMs, result.size, true, result.detail, nowSecs());
        break;
    case O::Error:
        ++m_counters.errors;
        m_index->recordFailure(result.path, result.mtimeMs, result.size, false, result.detail, nowSecs());
        break;
    case O::Skipped:
        ++m_counters.skipped;
        m_index->recordSkipped(result.path, result.mtimeMs, result.size, result.detail);
        break;
    case O::Gone:
        m_index->forget(result.path);
        break;
    }

    if (result.outcome == O::Made || result.outcome == O::Cached) {
        for (int bucket : result.buckets)
            Q_EMIT thumbnailReady(result.path, bucket);
        QList<int> missing;
        for (int b : extra)
            if (!result.buckets.contains(b))
                missing.append(b);
        if (!missing.isEmpty())
            m_queue.push(result.path, kind, Priority::Visible, missing);
    } else {
        Q_EMIT thumbnailUnavailable(result.path);
    }

    pump();
    scheduleStatus();
}

// --- crawling ------------------------------------------------------------

Priority Service::watchPriority(const WatchedFolder &watch) const
{
    return watch.lowPriority ? Priority::Background : Priority::Watched;
}

const WatchedFolder *Service::watchFor(const QString &path) const
{
    const WatchedFolder *best = nullptr;
    for (const WatchedFolder &w : m_config.watches) {
        if (w.paused || !isUnderOrSame(path, w.path))
            continue;
        if (!w.recursive && path != w.path && parentOf(path) != w.path)
            continue;
        if (!best || w.path.size() > best->path.size())
            best = &w;
    }
    return best;
}

void Service::crawlWatch(const QString &watchPath, bool verify)
{
    const auto watch = std::find_if(m_config.watches.cbegin(), m_config.watches.cend(),
                                    [&](const WatchedFolder &w) { return w.path == watchPath; });
    if (watch == m_config.watches.cend() || *m_shutdown)
        return;
    WatchState &ws = m_watchState[watchPath];
    ws.kind = kindOf(watchPath);
    if (paused() || !m_config.crawls(*watch, ws.kind) || ws.crawling)
        return;
    if (m_health->isOffline(rootOf(watchPath))) {
        ws.error = QStringLiteral("offline");
        scheduleStatus();
        return;
    }
    ws.crawling = true;
    ws.cancel = std::make_shared<std::atomic<bool>>(false);
    crawlFolder(watchPath, watch->recursive, watchPriority(*watch), m_config.sizes, watchPath, ws.cancel,
                !verify, false);
    scheduleStatus();
}

void Service::crawlFolder(const QString &folder, bool recursive, Priority priority, const QList<int> &buckets,
                          const QString &watchPath, const std::shared_ptr<std::atomic<bool>> &cancel,
                          bool useIndex, bool partial)
{
    if (m_health->isOffline(rootOf(folder)))
        return;
    ++m_crawlsRunning;
    m_wasIdle = false;
    const quint64 activity = beginActivity(folder);
    m_crawlPool->start([this, folder, recursive, priority, buckets, watchPath, cancel, useIndex, partial, activity] {
        const CrawlResult result = crawl(folder, recursive, cancel, [&](QList<FoundFile> batch) {
            QMetaObject::invokeMethod(this, [this, batch, priority, buckets, useIndex, cancel] {
                onBatch(batch, priority, buckets, useIndex, cancel);
            }, Qt::QueuedConnection);
        });
        QMetaObject::invokeMethod(this, [this, result, watchPath, partial, activity] {
            --m_crawlsRunning;
            endActivity(activity);
            onCrawlDone(result, watchPath, partial);
        }, Qt::QueuedConnection);
    });
}

void Service::onBatch(const QList<FoundFile> &files, Priority priority, const QList<int> &buckets,
                      bool useIndex, const std::shared_ptr<std::atomic<bool>> &cancel)
{
    if ((cancel && *cancel) || *m_shutdown)
        return;
    const qint64 now = nowSecs();
    for (const FoundFile &file : files) {
        if (useIndex && !m_index->needsWork(file.path, file.mtimeMs, file.size, buckets, now))
            continue;
        if (m_runningPaths.contains(file.path))
            continue;
        LocationKind k;
        if (m_health->isOffline(rootOf(file.path, &k)))
            continue;
        m_queue.push(file.path, k, priority, buckets);
    }
    pump();
    scheduleStatus();
}

void Service::onCrawlDone(const CrawlResult &result, const QString &watchPath, bool partial)
{
    if (!result.error.isEmpty()) {
        LocationKind k;
        const QString root = rootOf(result.root, &k);
        m_health->reportTrouble(root, k, QStringLiteral("scan failed: %1").arg(result.error));
    }
    if (!watchPath.isEmpty() && m_watchState.contains(watchPath)) {
        WatchState &ws = m_watchState[watchPath];
        const WatchedFolder *watch = nullptr;
        for (const WatchedFolder &w : m_config.watches)
            if (w.path == watchPath)
                watch = &w;

        if (!partial) {
            ws.crawling = false;
            if (!result.cancelled) {
                ws.lastScan = nowSecs();
                ws.files = result.files;
                ws.error = result.error;
                m_index->recordScan(watchPath, ws.lastScan, result.files, result.error);
                if (result.error.isEmpty())
                    qCInfo(lcThumbd).noquote() << "scanned" << watchPath << "-" << result.files << "files";
                else
                    qCWarning(lcThumbd).noquote() << "scan of" << watchPath << "failed:" << result.error;
            }
        } else if (watch && watch->recursive && !result.cancelled) {
            // New subfolders appeared in a changed folder: take them in whole.
            const QStringList watched = m_dirWatcher.directories();
            for (const QString &sub : result.notWalked)
                if (!watched.contains(sub))
                    crawlFolder(sub, true, watchPriority(*watch), m_config.sizes, watchPath, ws.cancel, true, true);
        }
        if (ws.kind == LocationKind::Local && !result.cancelled && result.error.isEmpty())
            watchLocalFolders(result.folders);
    }
    pump();
    scheduleStatus();
}

void Service::checkPolls()
{
    const qint64 now = nowSecs();
    for (const WatchedFolder &watch : std::as_const(m_config.watches)) {
        auto it = m_watchState.find(watch.path);
        if (it == m_watchState.end() || it->crawling)
            continue;
        const int minutes = m_config.policy(it->kind).pollMinutes;
        if (minutes > 0 && now - it->lastScan >= qint64(minutes) * 60)
            crawlWatch(watch.path, false);
    }
}

void Service::checkDriveChanges()
{
    if (paused() || *m_shutdown)
        return;
    // Which rclone Drive remotes do the watched folders live on?
    QHash<QString, LocationInfo> remotes;
    for (const WatchedFolder &watch : std::as_const(m_config.watches)) {
        const LocationInfo where = m_detector.classify(watch.path);
        if (where.kind == LocationKind::Drive && !where.remote.isEmpty() && !where.mountPoint.isEmpty()
            && m_config.crawls(watch, where.kind))
            remotes.insert(where.remote, where);
    }
    for (auto it = remotes.cbegin(); it != remotes.cend(); ++it) {
        const QString remote = it.key();
        if (m_driveChangesRunning.contains(remote))
            continue;
        m_driveChangesRunning.insert(remote);
        m_driveRemotes.insert(remote);
        const LocationInfo where = it.value();
        m_crawlPool->start([this, remote, where] {
            QStringList folders;
            QString error;
            const auto status = DriveAccount::forRemote(remote)->changedFolders(&folders, &error);
            QMetaObject::invokeMethod(this, [this, remote, where, folders, status, error] {
                m_driveChangesRunning.remove(remote);
                if (status != DriveAccount::Status::Ok) {
                    if (status != DriveAccount::Status::NoAuth)
                        qCInfo(lcThumbd).noquote() << "Drive changes check for" << remote << "failed:" << error;
                    return;
                }
                for (const QString &folder : folders) {
                    // Remote path → local path under the mount.
                    QString rel = folder;
                    if (!where.remotePath.isEmpty()) {
                        if (rel != where.remotePath && !rel.startsWith(where.remotePath + QLatin1Char('/')))
                            continue;
                        rel = rel.mid(where.remotePath.size() + 1);
                    }
                    const QString local = rel.isEmpty() ? where.mountPoint : where.mountPoint + QLatin1Char('/') + rel;
                    const WatchedFolder *watch = watchFor(local);
                    if (!watch)
                        continue;
                    auto ws = m_watchState.find(watch->path);
                    if (ws == m_watchState.end() || !m_config.crawls(*watch, ws->kind))
                        continue;
                    if (!ws->cancel)
                        ws->cancel = std::make_shared<std::atomic<bool>>(false);
                    qCInfo(lcThumbd).noquote() << "Drive says" << local << "changed";
                    crawlFolder(local, false, watchPriority(*watch), m_config.sizes, watch->path, ws->cancel, true, true);
                }
            }, Qt::QueuedConnection);
        });
    }
}

void Service::watchLocalFolders(const QStringList &folders)
{
    const QStringList current = m_dirWatcher.directories();
    QStringList add;
    for (const QString &folder : folders)
        if (!current.contains(folder))
            add.append(folder);
    const qsizetype room = kMaxLocalWatches - current.size();
    if (add.size() > room) {
        qCWarning(lcThumbd) << "too many local folders to watch for changes; the rest rely on the periodic rescan";
        add = add.mid(0, qMax<qsizetype>(0, room));
    }
    if (!add.isEmpty())
        m_dirWatcher.addPaths(add);
}

void Service::unwatchUnder(const QString &folder)
{
    QStringList remove;
    for (const QString &dir : m_dirWatcher.directories())
        if (isUnderOrSame(dir, folder))
            remove.append(dir);
    if (!remove.isEmpty())
        m_dirWatcher.removePaths(remove);
}

void Service::onDirectoryChanged(const QString &dir)
{
    m_changedDirs.insert(dir);
    m_dirDebounce.start();
}

void Service::processChangedDirs()
{
    const QSet<QString> dirs = std::exchange(m_changedDirs, {});
    for (const QString &dir : dirs) {
        const WatchedFolder *watch = watchFor(dir);
        if (!watch || paused())
            continue;
        auto it = m_watchState.find(watch->path);
        if (it == m_watchState.end() || !m_config.crawls(*watch, it->kind))
            continue;
        if (!it->cancel)
            it->cancel = std::make_shared<std::atomic<bool>>(false);
        crawlFolder(dir, false, watchPriority(*watch), m_config.sizes, watch->path, it->cancel, true, true);
    }
}

// --- clients (windows) ---------------------------------------------------

bool Service::wantedByClient(const QString &path) const
{
    const QString parent = parentOf(path);
    for (const Client &c : m_clients)
        if (c.visible.contains(path) || c.folder == parent)
            return true;
    return false;
}

void Service::demoteOrDrop(const QString &path)
{
    if (!m_queue.contains(path))
        return;
    const QString parent = parentOf(path);
    for (const Client &c : std::as_const(m_clients)) {
        if (c.visible.contains(path))
            return;
    }
    for (const Client &c : std::as_const(m_clients)) {
        if (c.folder == parent) {
            m_queue.demote(path, Priority::OpenFolder);
            return;
        }
    }
    const WatchedFolder *watch = watchFor(path);
    if (watch && !paused() && m_config.crawls(*watch, kindOf(path)))
        m_queue.demote(path, watchPriority(*watch));
    else
        m_queue.remove(path);
}

void Service::prioritise(const QString &client, const QStringList &visible, const QString &folder, int size)
{
    if (*m_shutdown)
        return;
    const int bucket = ThumbnailCache::bucketFor(size > 0 ? size : 128);
    Client &c = m_clients[client];
    const QStringList oldVisible = std::exchange(c.visible, visible);
    const QString oldFolder = c.folder;
    c.bucket = bucket;

    for (const QString &path : visible) {
        if (m_runningPaths.contains(path)) {
            QList<int> &extra = m_runningPaths[path];
            if (!extra.contains(bucket))
                extra.append(bucket);
            continue;
        }
        LocationKind k;
        if (m_health->isOffline(rootOf(path, &k))) {
            Q_EMIT thumbnailUnavailable(path); // the window keeps its cached thumbnail or icon
            continue;
        }
        m_queue.push(path, k, Priority::Visible, { bucket });
    }

    if (folder != oldFolder) {
        if (c.folderCrawl)
            *c.folderCrawl = true;
        c.folder = folder;
        for (const QString &path : m_queue.pathsIn(oldFolder))
            demoteOrDrop(path);
        if (!folder.isEmpty()) {
            c.folderCrawl = std::make_shared<std::atomic<bool>>(false);
            // Not the index: an open folder is checked against the cache
            // itself, so thumbnails someone deleted get made again.
            crawlFolder(folder, false, Priority::OpenFolder, { bucket }, QString(), c.folderCrawl, false, false);
        }
    }

    for (const QString &path : oldVisible)
        if (!visible.contains(path))
            demoteOrDrop(path);

    pump();
    scheduleStatus();
}

void Service::forgetClient(const QString &client)
{
    auto it = m_clients.find(client);
    if (it == m_clients.end())
        return;
    const Client c = it.value();
    m_clients.erase(it);
    if (c.folderCrawl)
        *c.folderCrawl = true;
    for (const QString &path : c.visible)
        demoteOrDrop(path);
    if (!c.folder.isEmpty())
        for (const QString &path : m_queue.pathsIn(c.folder))
            demoteOrDrop(path);
    scheduleStatus();
    checkIdle();
}

void Service::setPaused(bool paused)
{
    const bool was = this->paused();
    m_userPaused = paused;
    if (this->paused()) {
        for (auto &ws : m_watchState)
            if (ws.cancel)
                *ws.cancel = true;
    } else if (was) {
        for (const WatchedFolder &watch : std::as_const(m_config.watches))
            crawlWatch(watch.path, false);
    }
    pump();
    scheduleStatus();
}

void Service::scanNow()
{
    for (const WatchedFolder &watch : std::as_const(m_config.watches))
        crawlWatch(watch.path, true);
}

// --- status --------------------------------------------------------------

QString Service::rootOf(const QString &path, LocationKind *kind) const
{
    return LocationHealth::rootOf(m_detector, path, kind);
}

quint64 Service::beginActivity(const QString &path)
{
    LocationKind kind;
    const QString root = rootOf(path, &kind);
    if (root.isEmpty())
        return 0;
    const quint64 id = m_nextActivity++;
    m_activities.insert(id, { root, kind, QDateTime::currentMSecsSinceEpoch() });
    return id;
}

void Service::endActivity(quint64 id)
{
    m_activities.remove(id);
}

void Service::watchdog()
{
    if (!paused()) {
        for (const WatchedFolder &watch : std::as_const(m_config.watches)) {
            if (watch.paused)
                continue;
            LocationKind kind;
            const QString root = rootOf(watch.path, &kind);
            m_health->checkIfDue(root, kind, m_options.healthCheckMs);
        }
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (const Activity &a : std::as_const(m_activities))
        if (now - a.startedMs > m_options.stuckMs)
            m_health->reportTrouble(a.root, a.kind,
                                    QStringLiteral("work there has waited over %1 s").arg(m_options.stuckMs / 1000));
}

void Service::onWentOffline(const QString &root)
{
    // Stop queueing work there; what's cached stays cached.
    m_queue.removeUnder(root);
    for (auto it = m_watchState.begin(); it != m_watchState.end(); ++it) {
        if (rootOf(it.key()) == root) {
            if (it->cancel)
                *it->cancel = true;
            it->error = QStringLiteral("offline");
        }
    }
    pump();
    scheduleStatus();
}

void Service::onCameOnline(const QString &root)
{
    for (const WatchedFolder &watch : std::as_const(m_config.watches)) {
        if (rootOf(watch.path) != root)
            continue;
        auto it = m_watchState.find(watch.path);
        if (it != m_watchState.end()) {
            it->error.clear();
            it->cancel = std::make_shared<std::atomic<bool>>(false);
        }
        crawlWatch(watch.path, false);
    }
    pump();
    scheduleStatus();
}

LocationKind Service::kindOf(const QString &path) const
{
    return m_detector.classify(path).kind;
}

void Service::refreshDetector()
{
    if (!m_fixedDetector)
        m_detector = LocationDetector::fromSystem();
}

bool Service::idle() const
{
    int running = 0;
    for (int r : m_running)
        running += r;
    if (running > 0 || m_crawlsRunning > 0)
        return false;
    if (paused())
        return m_queue.count(Priority::Visible) + m_queue.count(Priority::OpenFolder) == 0;
    return m_queue.size() == 0;
}

void Service::checkIdle()
{
    const bool now = idle();
    if (now && !m_wasIdle) {
        m_index->flush();
        Q_EMIT becameIdle();
    }
    m_wasIdle = now;
}

void Service::scheduleStatus()
{
    if (!m_statusTimer.isActive())
        m_statusTimer.start();
}

QJsonObject Service::status() const
{
    int running = 0;
    for (int r : m_running)
        running += r;
    const bool crawling = m_crawlsRunning > 0;

    QJsonObject byPriority;
    for (Priority p : { Priority::Visible, Priority::OpenFolder, Priority::Watched, Priority::Background })
        byPriority.insert(priorityName(p), m_queue.count(p));

    QJsonArray watches;
    for (const WatchedFolder &watch : m_config.watches) {
        const WatchState ws = m_watchState.value(watch.path);
        const LocationKind kind = m_watchState.contains(watch.path) ? ws.kind : kindOf(watch.path);
        QJsonObject w;
        w.insert(QStringLiteral("path"), watch.path);
        w.insert(QStringLiteral("kind"), kindName(kind));
        w.insert(QStringLiteral("paused"), watch.paused);
        w.insert(QStringLiteral("precache"), m_config.crawls(watch, kind));
        w.insert(QStringLiteral("scanning"), ws.crawling);
        w.insert(QStringLiteral("last_scan"), ws.lastScan);
        w.insert(QStringLiteral("files"), ws.files);
        w.insert(QStringLiteral("queued"), int(m_queue.pathsIn(watch.path).size()));
        w.insert(QStringLiteral("offline"), m_health && m_health->isOffline(rootOf(watch.path)));
        if (!ws.error.isEmpty())
            w.insert(QStringLiteral("error"), ws.error);
        watches.append(w);
    }

    QJsonObject session;
    session.insert(QStringLiteral("made"), m_counters.made);
    session.insert(QStringLiteral("already_cached"), m_counters.cached);
    session.insert(QStringLiteral("failed"), m_counters.failed);
    session.insert(QStringLiteral("errors"), m_counters.errors);
    session.insert(QStringLiteral("skipped"), m_counters.skipped);
    QJsonObject madeFrom;
    for (auto it = m_madeFrom.cbegin(); it != m_madeFrom.cend(); ++it)
        madeFrom.insert(it.key(), it.value());
    session.insert(QStringLiteral("made_from"), madeFrom);

    QJsonArray locations;
    bool anyOffline = false;
    if (m_health) {
        for (const LocationHealth::Entry &e : m_health->entries()) {
            QJsonObject l;
            l.insert(QStringLiteral("root"), e.root);
            l.insert(QStringLiteral("kind"), kindName(e.kind));
            l.insert(QStringLiteral("offline"), e.offline);
            if (e.offline) {
                l.insert(QStringLiteral("reason"), e.reason);
                l.insert(QStringLiteral("since"), e.since);
                anyOffline = true;
            }
            locations.append(l);
        }
    }

    QString state = QStringLiteral("idle");
    if (paused())
        state = QStringLiteral("paused");
    else if (anyOffline)
        state = QStringLiteral("warning");
    else if (running > 0 || m_queue.size() > 0 || crawling)
        state = QStringLiteral("working");

    QJsonObject o;
    o.insert(QStringLiteral("state"), state);
    o.insert(QStringLiteral("paused"), paused());
    o.insert(QStringLiteral("queued"), m_queue.size());
    o.insert(QStringLiteral("queued_by_priority"), byPriority);
    o.insert(QStringLiteral("running"), running);
    o.insert(QStringLiteral("scanning"), crawling);
    o.insert(QStringLiteral("locations"), locations);
    o.insert(QStringLiteral("session"), session);
    o.insert(QStringLiteral("watches"), watches);
    QJsonArray drives;
    for (const QString &remote : m_driveRemotes) {
        const DriveAccount::State st = DriveAccount::forRemote(remote)->state();
        QJsonObject d;
        d.insert(QStringLiteral("remote"), remote);
        d.insert(QStringLiteral("signed_in"), st.signedIn);
        d.insert(QStringLiteral("api_calls"), st.apiCalls);
        d.insert(QStringLiteral("thumbnails_fetched"), st.thumbnailsFetched);
        if (!st.lastError.isEmpty())
            d.insert(QStringLiteral("error"), st.lastError);
        drives.append(d);
    }
    if (!drives.isEmpty())
        o.insert(QStringLiteral("google_drive"), drives);
    o.insert(QStringLiteral("config_path"), m_options.configPath);
    if (!m_configError.isEmpty())
        o.insert(QStringLiteral("config_error"), m_configError);
    return o;
}

} // namespace crow
