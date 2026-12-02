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

    // Poll now (a poll already running is followed by another).
    void pollNow();

    // Told about every listing before names are compared; return false to
    // skip the comparison (the owner reloads instead, say).
    void setOnListed(std::function<bool(bool ok)> hook) { m_onListed = std::move(hook); }
    // How long the current listing has been running (0 when none is).
    qint64 busyForMs() const;

private:
    void onListed(const QSet<QString> &names, bool ok);

    QString m_folder;
    NamesFn m_names;
    RefreshFn m_refresh;
    QTimer m_timer;
    std::function<bool(bool ok)> m_onListed;
    bool m_busy = false;
    bool m_again = false; // asked for while busy: poll again when done
    qint64 m_busySince = 0;
    struct Alive;
    std::shared_ptr<Alive> m_alive;
};

} // namespace crow
