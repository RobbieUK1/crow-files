#pragma once

// crow-files: ~/.local/share/crow-files/index.sqlite (spec: "Cache").
//
// Remembers which files are already done (so a crawl of 50,000 files does
// not reopen 50,000 cached thumbnails to check them), which failed and when
// to retry, and when each watched folder was last scanned.
//
// Used from crow-thumbd's main thread only. Writes are grouped into one
// transaction that is committed on flush(), which the service calls on a
// short timer.

#include <QList>
#include <QSqlDatabase>
#include <QString>

namespace crow {

class Index
{
public:
    // Skipped: unsupported or over a size limit; looked at again if the
    // limits change (clearSkipped) or the file does.
    enum class State { Done = 0, Failed = 1, Error = 2, Skipped = 3 };

    explicit Index(const QString &databasePath);
    ~Index();
    Index(const Index &) = delete;
    Index &operator=(const Index &) = delete;

    bool isOpen() const { return m_open; }
    QString errorString() const { return m_error; }

    // True when this version of the file still needs work for these sizes:
    // never seen, changed since, sizes missing, or a retry is due.
    bool needsWork(const QString &path, qint64 mtimeMs, qint64 size, const QList<int> &buckets,
                   qint64 nowSecs) const;

    void recordDone(const QString &path, qint64 mtimeMs, qint64 size, const QList<int> &buckets);
    // permanent = the file can't be thumbnailed (bad data, unsupported):
    // not retried until it changes. Otherwise (I/O error, mount trouble) it
    // is retried with backoff: 1, 2, 4 ... minutes, at most a day.
    void recordFailure(const QString &path, qint64 mtimeMs, qint64 size, bool permanent,
                       const QString &error, qint64 nowSecs);
    void recordSkipped(const QString &path, qint64 mtimeMs, qint64 size, const QString &why);
    void clearSkipped();
    void forget(const QString &path);

    void recordScan(const QString &folder, qint64 whenSecs, int files, const QString &error);
    qint64 lastScan(const QString &folder) const; // 0 = never
    int scannedFiles(const QString &folder) const;

    int count(State state) const;
    void flush();

    static int bucketMask(const QList<int> &buckets);
    static qint64 backoffSeconds(int attempts);

private:
    void begin();

    QString m_connection;
    bool m_open = false;
    bool m_inTransaction = false;
    QString m_error;
};

} // namespace crow
