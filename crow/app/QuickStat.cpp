#include "QuickStat.h"

#include "LocationDetector.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QHash>
#include <QFile>
#include <QMutex>

#include <cerrno>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <sys/stat.h>
#include <thread>

namespace crow {

namespace {

PathKind statKind(const QByteArray &path)
{
    struct stat st {};
    if (::stat(path.constData(), &st) != 0)
        // Only "no such file" is missing; "can't reach it" (ENOTCONN, EIO, a
        // timeout from a dead NAS) is unknown, so the folder still opens and
        // shows itself as offline.
        return errno == ENOENT || errno == ENOTDIR || errno == EACCES || errno == ELOOP || errno == ENAMETOOLONG
                   ? PathKind::Missing : PathKind::Unknown;
    return S_ISDIR(st.st_mode) ? PathKind::Folder : PathKind::File;
}

} // namespace

bool isNetworkPath(const QString &path)
{
    static QMutex mutex;
    static LocationDetector detector;
    static QElapsedTimer age;
    QMutexLocker lock(&mutex);
    if (!age.isValid() || age.elapsed() > 5000) {
        detector = LocationDetector::fromSystem(); // /proc and ~/.config: local reads only
        age.restart();
    }
    return detector.classify(path).kind != LocationKind::Local;
}

std::optional<bool> sameFilesystemQuick(const QString &a, const QString &b)
{
    if (!a.startsWith(QLatin1Char('/')) || !b.startsWith(QLatin1Char('/')))
        return std::nullopt;
    if (!isNetworkPath(a) && !isNetworkPath(b))
        return std::nullopt;
    const LocationDetector detector = LocationDetector::fromSystem();
    const QString ma = detector.classify(a).mountPoint;
    const QString mb = detector.classify(b).mountPoint;
    return !ma.isEmpty() && ma == mb;
}

PathKind pathKind(const QString &path, int waitMs)
{
    if (path.isEmpty())
        return PathKind::Missing;
    const QByteArray encoded = QFile::encodeName(path);
    if (!isNetworkPath(path))
        return statKind(encoded);

    // A path that just went unanswered is asked about again by the next
    // step of opening a window: don't wait for it twice.
    static QMutex recentMutex;
    static QHash<QString, qint64> recentlyUnknown; // path -> until (ms)
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    {
        QMutexLocker lock(&recentMutex);
        if (recentlyUnknown.value(path) > now)
            return PathKind::Unknown;
    }

    struct Shared
    {
        std::mutex mutex;
        std::condition_variable done;
        bool finished = false;
        PathKind kind = PathKind::Unknown;
    };
    auto shared = std::make_shared<Shared>();
    std::thread([shared, encoded] {
        const PathKind kind = statKind(encoded); // may never return on a dead mount
        std::lock_guard lock(shared->mutex);
        shared->kind = kind;
        shared->finished = true;
        shared->done.notify_all();
    }).detach();
    std::unique_lock lock(shared->mutex);
    if (!shared->done.wait_for(lock, std::chrono::milliseconds(waitMs), [&] { return shared->finished; })) {
        QMutexLocker recent(&recentMutex);
        if (recentlyUnknown.size() > 100)
            recentlyUnknown.clear();
        recentlyUnknown.insert(path, now + 3000);
    }
    return shared->kind;
}

} // namespace crow
