#pragma once

// crow-files: an open Drive or NAS folder (spec: "Offline handling": "An
// offline NAS or a dead Drive mount shows as unavailable, and its cached
// thumbnails stay visible").
//
// omanta's folder model lists a folder once and then watches it. For a
// network folder, the model hands that second half to this object, which:
//   - notices a listing that has stopped making progress and checks the
//     location (share or mount) on a throwaway thread, again every
//     `recheckMs` while it stays quiet; a location that doesn't answer, or
//     an error that means "couldn't get there", makes the folder unavailable
//     (a merely slow one is waited for);
//   - while a listing is slow, and once unavailable: shows the rows
//     remembered from the last visit (FolderMemory) with a note in the status
//     bar; real rows replace them as they arrive;
//   - on unavailable: drops the stuck listing and reloads by itself once the
//     folder answers again;
//   - while the folder is shown: polls it for changes (FolderPoller) and, if
//     its location goes offline, keeps the rows and says so;
//   - after every complete listing: remembers the rows for next time.
// A location already known to be offline isn't listed at all (each attempt
// would leave another thread stuck on the dead mount).

#include "FileEntry.h"
#include "FolderMemory.h"

#include <QElapsedTimer>
#include <QList>
#include <QObject>
#include <QString>
#include <QTimer>

#include <functional>

namespace crow {

class FolderPoller;
class LocationHealth;

// The window's one view of which locations answer (shared by every folder,
// window and, later, the sidebar).
LocationHealth &locationHealth();

class NetworkFolder : public QObject
{
    Q_OBJECT

public:
    // What it needs from the folder model.
    struct Model
    {
        std::function<QList<FileEntry>()> entries;
        std::function<QStringList()> names;
        std::function<void(const QString &name)> refresh; // re-read one row
        std::function<void(const QList<FileEntry> &)> show; // replace all rows
        std::function<void()> abandonLoad; // forget the listing in progress
        std::function<void(const QString &)> setMessage; // status bar ("" = none)
        std::function<void()> reload;
    };
    struct Timing
    {
        int stallMs = 1500;    // no new rows for this long: show what was here, check the location
        int recheckMs = 10000; // ...and again this often while still quiet
        int pollMs = 10000;    // change polling while shown
        int pollStuckMs = 8000; // a poll running this long: check the location
    };
    enum class State { Loading, Shown, Unavailable };

    // Drive or NAS folder (by its local path)?
    static bool applies(const QString &folder);

    // What to ask GIO for when listing it: FileEntry's attributes, but the
    // file type judged from the name only. The full type, and the icon
    // (which GIO derives from it), make GIO open and read the start of any
    // file whose name is ambiguous (every .png: image/png or image/apng?):
    // on Drive that is a download per file, and a 200-photo folder took
    // minutes to list. FileEntry::fromInfo builds the icon from the type.
    static const char *listingAttributes();

    NetworkFolder(const QString &folder, Model model, QObject *parent, Timing timing);
    NetworkFolder(const QString &folder, Model model, QObject *parent)
        : NetworkFolder(folder, std::move(model), parent, Timing{})
    {
    }
    ~NetworkFolder() override;

    // Called by the model as it lists the folder.
    bool begin(); // false: the location is known to be offline; don't list
    void progress(bool rowsComing); // the listing moved on (rows about to be added?)
    void finished(const GError *error); // listing ended (error null = complete)

    State state() const { return m_state; }
    QString root() const { return m_root; }

private:
    void tick();
    void becomeUnavailable(const QString &why);
    void showMemory();
    void updateMessage();
    void startPolling();
    void reloadSoon();
    QString locationName() const;

    QString m_folder;
    QString m_root; // the share or mount it is on
    int m_rootKind = 0;
    Model m_model;
    Timing m_timing;
    State m_state = State::Loading;
    QElapsedTimer m_sinceProgress;
    bool m_waitingShown = false; // quiet for stallMs
    bool m_rowsSeen = false;     // the real listing has delivered rows
    bool m_showingMemory = false; // the rows shown are remembered ones
    bool m_memoryReady = false;
    RememberedFolder m_memory;
    QString m_reason; // why unavailable ("" = location offline)
    QTimer m_tick;
    FolderPoller *m_poller = nullptr;
    bool m_reloading = false;
};

} // namespace crow
