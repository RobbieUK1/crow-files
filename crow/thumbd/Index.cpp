#include "Index.h"

#include <QDir>
#include <QFileInfo>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>
#include <QVariant>

namespace crow {

namespace {

const char *kSchema[] = {
    "CREATE TABLE IF NOT EXISTS files ("
    "  path TEXT PRIMARY KEY,"
    "  mtime INTEGER NOT NULL,"
    "  size INTEGER NOT NULL,"
    "  state INTEGER NOT NULL,"
    "  buckets INTEGER NOT NULL DEFAULT 0,"
    "  attempts INTEGER NOT NULL DEFAULT 0,"
    "  next_retry INTEGER NOT NULL DEFAULT 0,"
    "  last_error TEXT)",
    "CREATE TABLE IF NOT EXISTS folders ("
    "  path TEXT PRIMARY KEY,"
    "  last_scan INTEGER NOT NULL,"
    "  files INTEGER NOT NULL DEFAULT 0,"
    "  last_error TEXT)",
    "CREATE TABLE IF NOT EXISTS meta (key TEXT PRIMARY KEY, value TEXT)",
    "INSERT OR IGNORE INTO meta VALUES ('schema', '1')",
};

} // namespace

int Index::bucketMask(const QList<int> &buckets)
{
    int mask = 0;
    for (int b : buckets)
        mask |= b == 128 ? 1 : b == 256 ? 2 : b == 512 ? 4 : b == 1024 ? 8 : 0;
    return mask;
}

qint64 Index::backoffSeconds(int attempts)
{
    const int exponent = qBound(0, attempts - 1, 20);
    return qMin<qint64>(60LL << exponent, 24 * 60 * 60);
}

Index::Index(const QString &databasePath)
    : m_connection(QStringLiteral("crow-index-") + QUuid::createUuid().toString(QUuid::WithoutBraces))
{
    QDir().mkpath(QFileInfo(databasePath).absolutePath());
    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connection);
    db.setDatabaseName(databasePath);
    if (!db.open()) {
        m_error = db.lastError().text();
        return;
    }
    QSqlQuery q(db);
    // WAL keeps a reader (a future status tool) from blocking the service.
    q.exec(QStringLiteral("PRAGMA journal_mode=WAL"));
    q.exec(QStringLiteral("PRAGMA synchronous=NORMAL"));
    for (const char *statement : kSchema) {
        if (!q.exec(QString::fromLatin1(statement))) {
            m_error = q.lastError().text();
            return;
        }
    }
    m_open = true;
}

Index::~Index()
{
    flush();
    {
        QSqlDatabase db = QSqlDatabase::database(m_connection, false);
        db.close();
    }
    QSqlDatabase::removeDatabase(m_connection);
}

void Index::begin()
{
    if (m_inTransaction || !m_open)
        return;
    m_inTransaction = QSqlDatabase::database(m_connection).transaction();
}

void Index::flush()
{
    if (!m_inTransaction)
        return;
    QSqlDatabase::database(m_connection).commit();
    m_inTransaction = false;
}

bool Index::needsWork(const QString &path, qint64 mtimeMs, qint64 size, const QList<int> &buckets,
                      qint64 nowSecs) const
{
    if (!m_open)
        return true;
    QSqlQuery q(QSqlDatabase::database(m_connection));
    q.prepare(QStringLiteral("SELECT mtime, size, state, buckets, next_retry FROM files WHERE path = ?"));
    q.addBindValue(path);
    if (!q.exec() || !q.next())
        return true;
    if (q.value(0).toLongLong() != mtimeMs || q.value(1).toLongLong() != size)
        return true; // changed since
    const auto state = State(q.value(2).toInt());
    const int wanted = bucketMask(buckets);
    switch (state) {
    case State::Done: return (q.value(3).toInt() & wanted) != wanted;
    case State::Failed:
    case State::Skipped: return false;
    case State::Error: return q.value(4).toLongLong() <= nowSecs;
    }
    return true;
}

void Index::recordDone(const QString &path, qint64 mtimeMs, qint64 size, const QList<int> &buckets)
{
    if (!m_open)
        return;
    begin();
    QSqlQuery q(QSqlDatabase::database(m_connection));
    // Sizes already made for this same version are kept, not replaced.
    q.prepare(QStringLiteral(
        "INSERT INTO files (path, mtime, size, state, buckets, attempts, next_retry, last_error) "
        "VALUES (?, ?, ?, 0, ?, 0, 0, NULL) "
        "ON CONFLICT(path) DO UPDATE SET "
        "  buckets = CASE WHEN files.mtime = excluded.mtime AND files.size = excluded.size AND files.state = 0 "
        "                 THEN files.buckets | excluded.buckets ELSE excluded.buckets END, "
        "  mtime = excluded.mtime, size = excluded.size, state = 0, attempts = 0, "
        "  next_retry = 0, last_error = NULL"));
    q.addBindValue(path);
    q.addBindValue(mtimeMs);
    q.addBindValue(size);
    q.addBindValue(bucketMask(buckets));
    q.exec();
}

void Index::recordFailure(const QString &path, qint64 mtimeMs, qint64 size, bool permanent,
                          const QString &error, qint64 nowSecs)
{
    if (!m_open)
        return;
    begin();
    QSqlDatabase db = QSqlDatabase::database(m_connection);
    int attempts = 0;
    {
        QSqlQuery q(db);
        q.prepare(QStringLiteral("SELECT attempts, mtime, size FROM files WHERE path = ? AND state = 2"));
        q.addBindValue(path);
        if (q.exec() && q.next() && q.value(1).toLongLong() == mtimeMs && q.value(2).toLongLong() == size)
            attempts = q.value(0).toInt();
    }
    ++attempts;
    QSqlQuery q(db);
    q.prepare(QStringLiteral("INSERT OR REPLACE INTO files "
                             "(path, mtime, size, state, buckets, attempts, next_retry, last_error) "
                             "VALUES (?, ?, ?, ?, 0, ?, ?, ?)"));
    q.addBindValue(path);
    q.addBindValue(mtimeMs);
    q.addBindValue(size);
    q.addBindValue(int(permanent ? State::Failed : State::Error));
    q.addBindValue(attempts);
    q.addBindValue(permanent ? 0 : nowSecs + backoffSeconds(attempts));
    q.addBindValue(error);
    q.exec();
}

void Index::recordSkipped(const QString &path, qint64 mtimeMs, qint64 size, const QString &why)
{
    if (!m_open)
        return;
    begin();
    QSqlQuery q(QSqlDatabase::database(m_connection));
    q.prepare(QStringLiteral("INSERT OR REPLACE INTO files "
                             "(path, mtime, size, state, buckets, attempts, next_retry, last_error) "
                             "VALUES (?, ?, ?, 3, 0, 0, 0, ?)"));
    q.addBindValue(path);
    q.addBindValue(mtimeMs);
    q.addBindValue(size);
    q.addBindValue(why);
    q.exec();
}

void Index::clearSkipped()
{
    if (!m_open)
        return;
    begin();
    QSqlQuery q(QSqlDatabase::database(m_connection));
    q.exec(QStringLiteral("DELETE FROM files WHERE state = 3"));
}

void Index::forget(const QString &path)
{
    if (!m_open)
        return;
    begin();
    QSqlQuery q(QSqlDatabase::database(m_connection));
    q.prepare(QStringLiteral("DELETE FROM files WHERE path = ?"));
    q.addBindValue(path);
    q.exec();
}

void Index::recordScan(const QString &folder, qint64 whenSecs, int files, const QString &error)
{
    if (!m_open)
        return;
    begin();
    QSqlQuery q(QSqlDatabase::database(m_connection));
    q.prepare(QStringLiteral("INSERT OR REPLACE INTO folders (path, last_scan, files, last_error) "
                             "VALUES (?, ?, ?, ?)"));
    q.addBindValue(folder);
    q.addBindValue(whenSecs);
    q.addBindValue(files);
    q.addBindValue(error.isEmpty() ? QVariant() : QVariant(error));
    q.exec();
}

qint64 Index::lastScan(const QString &folder) const
{
    if (!m_open)
        return 0;
    QSqlQuery q(QSqlDatabase::database(m_connection));
    q.prepare(QStringLiteral("SELECT last_scan FROM folders WHERE path = ?"));
    q.addBindValue(folder);
    return q.exec() && q.next() ? q.value(0).toLongLong() : 0;
}

int Index::scannedFiles(const QString &folder) const
{
    if (!m_open)
        return 0;
    QSqlQuery q(QSqlDatabase::database(m_connection));
    q.prepare(QStringLiteral("SELECT files FROM folders WHERE path = ?"));
    q.addBindValue(folder);
    return q.exec() && q.next() ? q.value(0).toInt() : 0;
}

int Index::count(State state) const
{
    if (!m_open)
        return 0;
    QSqlQuery q(QSqlDatabase::database(m_connection));
    q.prepare(QStringLiteral("SELECT COUNT(*) FROM files WHERE state = ?"));
    q.addBindValue(int(state));
    return q.exec() && q.next() ? q.value(0).toInt() : 0;
}

} // namespace crow
