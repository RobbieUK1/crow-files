#include "FolderPoller.h"

#include <QDateTime>
#include <QFile>
#include <QMutex>

#include <dirent.h>
#include <thread>

namespace crow {

struct FolderPoller::Alive
{
    QMutex mutex;
    FolderPoller *poller = nullptr;
};

FolderPoller::FolderPoller(const QString &folder, NamesFn currentNames, RefreshFn refresh, QObject *parent,
                           int intervalMs)
    : QObject(parent)
    , m_folder(folder)
    , m_names(std::move(currentNames))
    , m_refresh(std::move(refresh))
    , m_alive(std::make_shared<Alive>())
{
    m_alive->poller = this;
    m_timer.setInterval(intervalMs);
    connect(&m_timer, &QTimer::timeout, this, &FolderPoller::pollNow);
    m_timer.start();
}

FolderPoller::~FolderPoller()
{
    QMutexLocker lock(&m_alive->mutex);
    m_alive->poller = nullptr; // a listing still running finds no one to tell
}

void FolderPoller::pollNow()
{
    if (m_busy) {
        m_again = true; // what changed may have happened after it read the folder
        return;
    }
    m_busy = true;
    m_busySince = QDateTime::currentMSecsSinceEpoch();
    std::thread([alive = m_alive, path = QFile::encodeName(m_folder)] {
        QSet<QString> names;
        bool ok = false;
        if (DIR *dir = ::opendir(path.constData())) {
            ok = true;
            while (dirent *e = ::readdir(dir)) {
                const char *n = e->d_name;
                if (n[0] == '.' && (n[1] == 0 || (n[1] == '.' && n[2] == 0)))
                    continue;
                names.insert(QFile::decodeName(n));
            }
            ::closedir(dir);
        }
        QMutexLocker lock(&alive->mutex);
        if (FolderPoller *p = alive->poller)
            QMetaObject::invokeMethod(p, [p, names, ok] { p->onListed(names, ok); }, Qt::QueuedConnection);
    }).detach();
}

qint64 FolderPoller::busyForMs() const
{
    return m_busy ? QDateTime::currentMSecsSinceEpoch() - m_busySince : 0;
}

void FolderPoller::onListed(const QSet<QString> &names, bool ok)
{
    m_busy = false;
    if (m_again) {
        m_again = false;
        QMetaObject::invokeMethod(this, &FolderPoller::pollNow, Qt::QueuedConnection);
    }
    if (m_onListed && !m_onListed(ok))
        return;
    if (!ok)
        return; // unreachable now: keep what is shown
    const QStringList shownList = m_names();
    const QSet<QString> shown(shownList.cbegin(), shownList.cend());
    for (const QString &name : names)
        if (!shown.contains(name))
            m_refresh(name); // appeared
    for (const QString &name : shown)
        if (!names.contains(name))
            m_refresh(name); // gone: the refresh finds it missing and drops the row
}

} // namespace crow

#include "moc_FolderPoller.cpp" // own object file: using one class never pulls in the others
