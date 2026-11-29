#pragma once

// crow-files: crow-thumbd's priority queue (spec: "Priority queue").
//
// Pure bookkeeping, no I/O and no threads, so the ordering rules can be
// tested exactly. One file is queued at most once; asking again merges the
// sizes wanted and keeps the more urgent priority.

#include "LocationDetector.h"

#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>

#include <map>
#include <optional>

namespace crow {

enum class Priority {
    Visible = 0,    // on screen in some window
    OpenFolder = 1, // the rest of an open folder
    Watched = 2,    // watched folders, crawled on a schedule
    Background = 3, // whole locations, lowest rate
};

struct Job
{
    QString path;
    LocationKind kind = LocationKind::Local;
    Priority priority = Priority::Background;
    QList<int> buckets; // thumbnail sizes wanted, ascending
};

class JobQueue
{
public:
    // Adds the file, or merges into its existing entry. Returns true if the
    // file was newly added.
    bool push(const QString &path, LocationKind kind, Priority priority, const QList<int> &buckets);

    // The most urgent job for this kind of storage, no less urgent than
    // `worst`; first come first served within a priority. Removes it.
    std::optional<Job> take(LocationKind kind, Priority worst = Priority::Background);

    // Lowers a queued file to `to` (no-op if it is already at or below).
    void demote(const QString &path, Priority to);
    bool remove(const QString &path);
    // Drops every queued file under `folder` (itself included).
    int removeUnder(const QString &folder);

    // Queued files directly inside `folder` (not in its subfolders).
    QStringList pathsIn(const QString &folder) const;

    bool contains(const QString &path) const { return m_entries.contains(path); }
    std::optional<Priority> priorityOf(const QString &path) const;
    int size() const { return int(m_entries.size()); }
    int count(Priority priority) const;
    int count(LocationKind kind) const;
    void clear();

private:
    using Key = std::pair<int, quint64>; // (priority, sequence)
    struct Entry
    {
        Job job;
        Key key;
    };
    std::map<Key, QString> &lane(LocationKind kind) { return m_lanes[size_t(kind)]; }

    QHash<QString, Entry> m_entries;
    std::map<Key, QString> m_lanes[3];
    quint64 m_sequence = 0;
};

} // namespace crow
