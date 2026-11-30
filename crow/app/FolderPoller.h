#pragma once

// crow-files: change detection for an open Drive or NAS folder (spec: "NAS
// shares": "Use polling for change detection, since inotify is unreliable on
// network filesystems").
//
// omanta watches an open folder with inotify, set up on the window's
// thread. On a slow mount that setup waits on the network, and on a dead
// one it never returns; it also misses changes made elsewhere. So for
// network folders the watch is replaced by this: every few seconds the
// folder's names are listed on a throwaway thread (one at a time; a listing
// stuck on a dead mount just means no further polls until it returns), and
// names that appeared or disappeared are handed to the model's own
// per-file refresh.

#include <QObject>
#include <QSet>
#include <QStringList>
#include <QTimer>

#include <functional>
#include <memory>

namespace crow {

class FolderPoller : public QObject
{
    Q_OBJECT

public:
    using NamesFn = std::function<QStringList()>;
    using RefreshFn = std::function<void(const QString &name)>;

    FolderPoller(const QString &folder, NamesFn currentNames, RefreshFn refresh, QObject *parent,
                 int intervalMs = 10000);
    ~FolderPoller() override;

    // For tests: poll now.
    void pollNow();

private:
    void onListed(const QSet<QString> &names, bool ok);

    QString m_folder;
    NamesFn m_names;
    RefreshFn m_refresh;
    QTimer m_timer;
    bool m_busy = false;
    struct Alive;
    std::shared_ptr<Alive> m_alive;
};

} // namespace crow
