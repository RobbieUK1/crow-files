#include "NetworkTransfer.h"

#include "LocationDetector.h"
#include "QuickStat.h"

#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QMutex>
#include <QObject>
#include <QThread>

namespace crow {

namespace {

QMutex delaysMutex;
QList<int> retryDelaysMs = { 2000, 5000, 15000, 30000 };

const QString kRetryMarker = QStringLiteral(" — connection dropped, trying again");

} // namespace

bool isUnreachableError(const GError *error)
{
    if (!error || error->domain != G_IO_ERROR)
        return false;
    switch (error->code) {
    case G_IO_ERROR_FAILED: // EIO, what FUSE mounts return when the far end is gone
    case G_IO_ERROR_TIMED_OUT:
    case G_IO_ERROR_NOT_CONNECTED:
    case G_IO_ERROR_HOST_NOT_FOUND:
    case G_IO_ERROR_HOST_UNREACHABLE:
    case G_IO_ERROR_NETWORK_UNREACHABLE:
    case G_IO_ERROR_CONNECTION_REFUSED:
    case G_IO_ERROR_CONNECTION_CLOSED: // also BROKEN_PIPE
        return true;
    default:
        return false;
    }
}

bool anyNetworkPath(const QStringList &paths)
{
    for (const QString &path : paths)
        if (path.startsWith(QLatin1Char('/')) && isNetworkPath(path))
            return true;
    return false;
}

void setRetryDelaysForTesting(const QList<int> &delaysMs)
{
    QMutexLocker lock(&delaysMutex);
    retryDelaysMs = delaysMs;
}

bool withRetry(const std::function<bool(GError **)> &attempt, bool network, GCancellable *cancel,
               const std::function<void(int, int, int)> &waiting, GError **error)
{
    QList<int> delays;
    {
        QMutexLocker lock(&delaysMutex);
        delays = retryDelaysMs;
    }
    for (int retry = 0;; ++retry) {
        GError *local = nullptr;
        if (attempt(&local)) {
            return true;
        }
        const bool again = network && retry < delays.size() && isUnreachableError(local)
            && !g_cancellable_is_cancelled(cancel);
        if (!again) {
            g_propagate_error(error, local);
            return false;
        }
        g_clear_error(&local);
        const int delay = delays.at(retry);
        if (waiting)
            waiting((delay + 999) / 1000, retry + 1, int(delays.size()));
        // Short naps, so Cancel is still instant.
        for (int slept = 0; slept < delay; slept += 100) {
            if (g_cancellable_is_cancelled(cancel)) {
                g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_CANCELLED, "Cancelled");
                return false;
            }
            QThread::msleep(std::min(100, delay - slept));
        }
    }
}

QString retryNote(const QString &name, int seconds, int retry, int retries)
{
    return name + kRetryMarker + QObject::tr(" in %1 s (%2 of %3)").arg(seconds).arg(retry).arg(retries);
}

bool isRetryNote(const QString &text)
{
    return text.contains(kRetryMarker);
}

void removeLeftovers(QStringList &folders)
{
    for (auto it = folders.begin(); it != folders.end();) {
        // Only ever omanta's own temporary folders.
        if (!QFileInfo(*it).fileName().startsWith(QLatin1String(".omanta-copy-"))) {
            it = folders.erase(it);
            continue;
        }
        const QByteArray dir = QFile::encodeName(*it);
        GFile *folder = g_file_new_for_path(dir.constData());
        GFile *payload = g_file_get_child(folder, "payload");
        g_file_delete(payload, nullptr, nullptr); // may already be gone
        const bool removed = g_file_delete(folder, nullptr, nullptr)
            || !g_file_query_exists(folder, nullptr);
        g_object_unref(payload);
        g_object_unref(folder);
        it = removed ? folders.erase(it) : std::next(it);
    }
}

TransferPace::TransferPace()
{
    m_timer.setInterval(1000);
    QObject::connect(&m_timer, &QTimer::timeout, [this] { tick(); });
}

void TransferPace::start(bool watch, Limits limits)
{
    m_limits = limits;
    m_watch = watch;
    m_clock.start();
    m_samples.clear();
    m_lastDone = -1;
    m_lastAdvanceMs = 0;
    m_name.clear();
    m_lastText.clear();
    if (watch)
        m_timer.start();
    else
        m_timer.stop();
}

void TransferPace::stop()
{
    m_watch = false;
    m_timer.stop();
}

QString TransferPace::describe(const QString &name, qint64 done)
{
    m_name = name;
    if (!m_watch)
        return name;
    const qint64 now = m_clock.elapsed();
    if (done > m_lastDone) {
        m_lastDone = done;
        m_lastAdvanceMs = now;
    }
    record(now);
    return compose(now);
}

void TransferPace::record(qint64 now)
{
    if (m_lastDone >= 0)
        m_samples.append({ now, m_lastDone });
    while (m_samples.size() > 2 && m_samples.at(1).first <= now - m_limits.windowMs)
        m_samples.removeFirst();
}

QString TransferPace::compose(qint64 now)
{
    const QString note = noteAt(now);
    m_lastText = note.isEmpty() ? m_name : m_name.isEmpty() ? note : m_name + QStringLiteral(" — ") + note;
    return m_lastText;
}

QString TransferPace::noteAt(qint64 now) const
{
    if (!m_watch || isRetryNote(m_name))
        return {}; // the retry says it all
    if (now - m_lastAdvanceMs >= m_limits.stalledMs)
        // Copies report progress in chunks (up to a few MB), so on a very
        // slow link this can be true while data still trickles: say both.
        return QObject::tr("no progress for %1 s; the connection is very slow or down")
            .arg((now - m_lastAdvanceMs) / 1000);
    if (m_samples.size() < 2 || now < m_limits.windowMs)
        return {};
    const auto &[t0, d0] = m_samples.first();
    const qint64 span = now - t0;
    if (span < m_limits.windowMs - 1000)
        return {};
    const qint64 rate = (m_lastDone - d0) * 1000 / std::max<qint64>(span, 1);
    // Progress comes in chunks: a quiet spell between two is not "0 B/s"
    // (a real stop is the stalled case above).
    if (rate <= 0 || rate >= m_limits.slowBytesPerSec)
        return {};
    return QObject::tr("slow connection (%1/s)").arg(QLocale().formattedDataSize(rate, 0, QLocale::DataSizeSIFormat));
}

void TransferPace::tick()
{
    if (!m_watch)
        return;
    // Time passing, not progress: no new advance is recorded.
    const QString before = m_lastText;
    const qint64 now = m_clock.elapsed();
    record(now);
    const QString text = compose(now);
    if (text != before && m_onChange)
        m_onChange(text);
}

GFile *directFile(GFile *file)
{
    if (!file || !g_file_is_native(file))
        return file ? G_FILE(g_object_ref(file)) : nullptr;
    char *raw = g_file_get_path(file);
    const QString path = raw ? QString::fromUtf8(raw) : QString();
    g_free(raw);
    // CROW_GVFS_DIR: tests stand a folder in for GVfs's.
    const QString gvfs = qEnvironmentVariable("CROW_GVFS_DIR",
                                              QString::fromUtf8(g_get_user_runtime_dir()) + QStringLiteral("/gvfs"))
        + QLatin1Char('/');
    if (path.isEmpty() || path.startsWith(gvfs))
        return G_FILE(g_object_ref(file));
    const QString resolved = LocationDetector::fromSystem().followLocalLinks(path);
    if (resolved == path || !resolved.startsWith(gvfs))
        return G_FILE(g_object_ref(file));
    return g_file_new_for_path(resolved.toUtf8().constData());
}

} // namespace crow
