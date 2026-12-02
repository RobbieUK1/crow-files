#pragma once

// crow-files: copies to and from Drive and NAS (spec: "Network-safe copies":
// temporary name then rename, retry on brief disconnects, a slow-transfer
// warning).
//
// omanta already writes every copied file under a temporary name (a hidden
// ".omanta-copy-…" folder beside it) and renames it into place only when
// complete. What this adds:
//   - withRetry: a file copy that fails because the far end couldn't be
//     reached is tried again after a pause (2 s, 5 s, 15 s, 30 s), when
//     either side is on a Drive/NAS location. Cancel still stops it at once.
//   - removeLeftovers: temporary folders a failed attempt couldn't remove
//     (the connection was down) are removed once it is back.
//   - TransferPace: watches a running copy's progress and words a warning
//     when it is very slow or has stopped moving.

#include <QElapsedTimer>
#include <QList>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <functional>
#include <gio/gio.h>
#include <utility>

namespace crow {

// "Couldn't get there" (as opposed to "not there", "not allowed", "full").
bool isUnreachableError(const GError *error);

// Is any of these (local) paths on a Drive or NAS location?
bool anyNetworkPath(const QStringList &paths);

// Runs `attempt` until it succeeds, fails for another reason, is cancelled,
// or the retries run out. `waiting(seconds, retry, retries)` is called
// before each pause. Worker thread only (it sleeps). On failure `error`
// holds the last attempt's error.
bool withRetry(const std::function<bool(GError **error)> &attempt, bool network, GCancellable *cancel,
               const std::function<void(int seconds, int retry, int retries)> &waiting, GError **error);

// The progress text while waiting to retry ("photo.jpg — connection
// dropped, trying again in 5 s (2 of 4)").
QString retryNote(const QString &name, int seconds, int retry, int retries);
bool isRetryNote(const QString &text);

// Removes each temporary copy folder (its "payload" first): best effort.
void removeLeftovers(QStringList &folders);

// The same file, reached the quickest way: a path through a local shortcut
// into a GVfs share (~/NAS/Plex/… -> /run/user/…/gvfs/smb-share:…/…) is
// given as the share's own path, which GIO hands straight to GVfs instead
// of going through its FUSE folder: a 40-file move on the NAS took 3.3 s
// the long way, 1.4 s this way. Anything else comes back as it is. Always
// a new reference. Reads local disk only (the shortcut).
GFile *directFile(GFile *file);

// For tests: the pauses between attempts, in ms.
void setRetryDelaysForTesting(const QList<int> &delaysMs);

class TransferPace
{
public:
    struct Limits
    {
        int windowMs = 10000;      // rate measured over this long
        qint64 slowBytesPerSec = 100000; // under this for a whole window: slow
        int stalledMs = 20000;     // no progress for this long: stalled
    };

    TransferPace();

    // A new operation; `watch` false (local only) keeps it quiet.
    void start(bool watch, Limits limits);
    void start(bool watch) { start(watch, Limits{}); }
    void stop();
    // Progress arrived: the text to show for the current item.
    QString describe(const QString &name, qint64 done);
    // Called every second while watching (stalls produce no progress).
    void setOnChange(std::function<void(const QString &text)> onChange) { m_onChange = std::move(onChange); }

    // For tests: the note for a given moment.
    QString noteAt(qint64 nowMs) const;

private:
    void tick();
    void record(qint64 now);
    QString compose(qint64 now);

    Limits m_limits;
    bool m_watch = false;
    QElapsedTimer m_clock;
    QList<std::pair<qint64, qint64>> m_samples; // (ms, bytes done)
    qint64 m_lastDone = -1;
    qint64 m_lastAdvanceMs = 0;
    QString m_name;
    QString m_lastText;
    QTimer m_timer;
    std::function<void(const QString &)> m_onChange;
};

} // namespace crow
