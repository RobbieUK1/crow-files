#include "JobQueue.h"

#include <algorithm>

namespace crow {

bool JobQueue::push(const QString &path, LocationKind kind, Priority priority, const QList<int> &buckets)
{
    auto it = m_entries.find(path);
    if (it == m_entries.end()) {
        Entry entry;
        entry.job = { path, kind, priority, buckets };
        std::sort(entry.job.buckets.begin(), entry.job.buckets.end());
        entry.key = { int(priority), m_sequence++ };
        lane(kind).emplace(entry.key, path);
        m_entries.insert(path, entry);
        return true;
    }

    Entry &entry = it.value();
    for (int bucket : buckets)
        if (!entry.job.buckets.contains(bucket))
            entry.job.buckets.append(bucket);
    std::sort(entry.job.buckets.begin(), entry.job.buckets.end());

    if (int(priority) < int(entry.job.priority)) {
        // Moving up: it joins the back of its new priority's line.
        lane(entry.job.kind).erase(entry.key);
        entry.job.priority = priority;
        entry.key = { int(priority), m_sequence++ };
        lane(entry.job.kind).emplace(entry.key, path);
    }
    return false;
}

std::optional<Job> JobQueue::take(LocationKind kind, Priority worst)
{
    auto &l = lane(kind);
    if (l.empty() || l.begin()->first.first > int(worst))
        return std::nullopt;
    const QString path = l.begin()->second;
    l.erase(l.begin());
    Job job = m_entries.take(path).job;
    return job;
}

void JobQueue::demote(const QString &path, Priority to)
{
    auto it = m_entries.find(path);
    if (it == m_entries.end() || int(it->job.priority) >= int(to))
        return;
    lane(it->job.kind).erase(it->key);
    it->job.priority = to;
    it->key = { int(to), m_sequence++ };
    lane(it->job.kind).emplace(it->key, path);
}

bool JobQueue::remove(const QString &path)
{
    auto it = m_entries.find(path);
    if (it == m_entries.end())
        return false;
    lane(it->job.kind).erase(it->key);
    m_entries.erase(it);
    return true;
}

int JobQueue::removeUnder(const QString &folder)
{
    const QString prefix = folder.endsWith(QLatin1Char('/')) ? folder : folder + QLatin1Char('/');
    QStringList doomed;
    for (auto it = m_entries.cbegin(); it != m_entries.cend(); ++it)
        if (it.key() == folder || it.key().startsWith(prefix))
            doomed.append(it.key());
    for (const QString &path : std::as_const(doomed))
        remove(path);
    return int(doomed.size());
}

QStringList JobQueue::pathsIn(const QString &folder) const
{
    const QString prefix = folder.endsWith(QLatin1Char('/')) ? folder : folder + QLatin1Char('/');
    QStringList paths;
    for (auto it = m_entries.cbegin(); it != m_entries.cend(); ++it)
        if (it.key().startsWith(prefix) && !it.key().mid(prefix.size()).contains(QLatin1Char('/')))
            paths.append(it.key());
    return paths;
}

std::optional<Priority> JobQueue::priorityOf(const QString &path) const
{
    auto it = m_entries.constFind(path);
    if (it == m_entries.cend())
        return std::nullopt;
    return it->job.priority;
}

int JobQueue::count(Priority priority) const
{
    int n = 0;
    for (const auto &l : m_lanes)
        for (const auto &[key, path] : l)
            n += key.first == int(priority) ? 1 : 0;
    return n;
}

int JobQueue::count(LocationKind kind) const
{
    return int(m_lanes[size_t(kind)].size());
}

void JobQueue::clear()
{
    m_entries.clear();
    for (auto &l : m_lanes)
        l.clear();
}

} // namespace crow
