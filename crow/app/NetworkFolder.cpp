#include "NetworkFolder.h"

#include "AppHealth.h"
#include "FolderMemory.h"
#include "FolderChanges.h"
#include "FolderPoller.h"
#include "LocationDetector.h"
#include "LocationHealth.h"
#include "NetworkTransfer.h"
#include "QuickStat.h"

#include <QFileInfo>
#include <QLoggingCategory>
#include <QLocale>

namespace crow {

Q_LOGGING_CATEGORY(lcFolder, "crow.folder", QtWarningMsg)


namespace {

} // namespace

const char *NetworkFolder::listingAttributes()
{
    static const QByteArray attributes = [] {
        QList<QByteArray> parts = QByteArray(FileEntry::queryAttributes()).split(',');
        parts.removeAll(QByteArrayLiteral(G_FILE_ATTRIBUTE_STANDARD_ICON));
        for (QByteArray &part : parts)
            if (part == G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE)
                part = G_FILE_ATTRIBUTE_STANDARD_FAST_CONTENT_TYPE;
        return parts.join(',');
    }();
    return attributes.constData();
}

bool NetworkFolder::applies(const QString &folder)
{
    return folder.startsWith(QLatin1Char('/')) && isNetworkPath(folder);
}

NetworkFolder::NetworkFolder(const QString &folder, Model model, QObject *parent, Timing timing)
    : QObject(parent)
    , m_folder(folder)
    , m_model(std::move(model))
    , m_timing(timing)
{
    LocationKind kind = LocationKind::Nas;
    m_root = LocationHealth::rootOf(LocationDetector::fromSystem(), folder, &kind); // local reads only
    m_rootKind = int(kind);

    LocationHealth &health = locationHealth();
    connect(&health, &LocationHealth::wentOffline, this, [this](const QString &root) {
        if (root != m_root)
            return;
        if (m_state == State::Loading)
            becomeUnavailable(QString());
        else
            updateMessage();
    });
    connect(&health, &LocationHealth::cameOnline, this, [this](const QString &root) {
        if (root == m_root && m_state != State::Loading)
            reloadSoon();
    });

    m_tick.setInterval(500);
    connect(&m_tick, &QTimer::timeout, this, &NetworkFolder::tick);

    // An operation that touched this folder: look now rather than at the
    // next poll. Names it touched here are re-read too (a file replaced
    // under the same name has no new name for the poll to notice).
    const QString resolved = LocationDetector::fromSystem().followLocalLinks(folder);
    connect(&FolderChanges::instance(), &FolderChanges::touched, this, [this, resolved](const QStringList &paths) {
        if (m_state != State::Shown || !m_poller)
            return;
        bool here = false;
        for (const QString &path : paths) {
            const QString parent = QFileInfo(path).path();
            if (path == m_folder || path == resolved) {
                here = true;
            } else if (parent == m_folder || parent == resolved) {
                here = true;
                m_model.refresh(QFileInfo(path).fileName());
            }
        }
        if (here)
            m_poller->pollNow();
    });
}

NetworkFolder::~NetworkFolder() = default;

bool NetworkFolder::begin()
{
    qCDebug(lcFolder).noquote() << "listing" << m_folder << "on" << m_root << "offline:" << locationHealth().isOffline(m_root);
    m_sinceProgress.start();
    // Look up what was here last time straight away (local disk), so it is
    // ready if the listing turns out slow or impossible.
    recallFolder(m_folder, this, [this](const RememberedFolder &memory) {
        m_memory = memory;
        m_memoryReady = true;
        if (m_state == State::Unavailable || (m_state == State::Loading && m_waitingShown && !m_rowsSeen))
            showMemory();
        updateMessage();
    });
    if (locationHealth().isOffline(m_root)) {
        becomeUnavailable(QString());
        return false;
    }
    m_tick.start();
    return true;
}

void NetworkFolder::progress(bool rowsComing)
{
    if (m_state != State::Loading)
        return;
    m_sinceProgress.restart();
    if (rowsComing) {
        m_rowsSeen = true;
        if (m_showingMemory) {
            m_showingMemory = false;
            m_model.show({}); // the real rows replace the remembered ones
        }
    }
    if (m_waitingShown) {
        m_waitingShown = false;
        updateMessage();
    }
}

void NetworkFolder::finished(const GError *error)
{
    qCDebug(lcFolder).noquote() << "listing ended" << m_folder << (error ? error->message : "complete")
                                << "state" << int(m_state);
    if (m_state != State::Loading)
        return;
    m_tick.stop();
    if (error && g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        return;
    if (isUnreachableError(error)) {
        locationHealth().reportTrouble(m_root, LocationKind(m_rootKind), QStringLiteral("a folder could not be listed"));
        becomeUnavailable(tr("Can't reach this folder"));
        return;
    }
    m_state = State::Shown;
    if (m_showingMemory) {
        // Ended without a single row (empty now, or an error omanta reports
        // itself): what is there now wins over what was.
        m_showingMemory = false;
        m_model.show({});
    }
    if (m_waitingShown) {
        m_waitingShown = false;
        if (!error)
            updateMessage();
    }
    if (!error)
        rememberFolder(m_folder, m_model.entries());
    startPolling();
}

void NetworkFolder::tick()
{
    // Only while listing. A slow folder isn't given up on for being slow
    // (a big Drive folder can take a while to come back all at once): its
    // location is checked, and only a location that doesn't answer makes it
    // unavailable (wentOffline). Meanwhile what was here last time is shown.
    const qint64 quiet = m_sinceProgress.elapsed();
    if (quiet < m_timing.stallMs)
        return;
    if (!m_waitingShown) {
        qCDebug(lcFolder).noquote() << "no progress for" << quiet << "ms:" << m_folder;
        m_waitingShown = true;
        if (!m_rowsSeen)
            showMemory();
        updateMessage();
        // Check now, even if the location answered a moment ago: it may
        // have gone since (never two checks at once, though).
        locationHealth().probe(m_root, LocationKind(m_rootKind));
        return;
    }
    locationHealth().checkIfDue(m_root, LocationKind(m_rootKind), m_timing.recheckMs);
}

void NetworkFolder::becomeUnavailable(const QString &why)
{
    qCDebug(lcFolder).noquote() << "unavailable" << m_folder << why;
    m_tick.stop();
    m_state = State::Unavailable;
    m_reason = why;
    m_model.abandonLoad();
    if (!m_showingMemory)
        showMemory();
    updateMessage();
    // Try the folder itself now and then; the location's own re-check also
    // brings it back (cameOnline).
    startPolling();
}

void NetworkFolder::showMemory()
{
    if (!m_memoryReady || !m_memory.found || m_showingMemory)
        return;
    m_showingMemory = true;
    m_model.show(m_memory.entries);
}

void NetworkFolder::updateMessage()
{
    const QString when = m_memoryReady && m_memory.found
        ? QLocale().toString(m_memory.savedAt.toLocalTime(), QLocale::ShortFormat)
        : QString();
    const bool offline = locationHealth().isOffline(m_root);
    QString text;
    switch (m_state) {
    case State::Loading:
        if (m_waitingShown)
            text = m_showingMemory ? tr("Still waiting for this folder — showing what was here on %1").arg(when)
                                   : tr("Still waiting for this folder…");
        break;
    case State::Unavailable: {
        const QString reason = offline || m_reason.isEmpty() ? tr("%1 is offline").arg(locationName()) : m_reason;
        if (m_showingMemory)
            text = tr("%1 — showing what was here on %2").arg(reason, when);
        else if (m_memoryReady)
            text = tr("%1 — not opened before, so nothing to show").arg(reason);
        else
            text = reason;
        break;
    }
    case State::Shown:
        if (offline)
            text = tr("%1 is offline — showing what was here when last reached").arg(locationName());
        break;
    }
    m_model.setMessage(text);
}

void NetworkFolder::startPolling()
{
    if (m_poller)
        return;
    m_poller = new FolderPoller(m_folder, m_model.names, m_model.refresh, this, m_timing.pollMs);
    m_poller->setOnListed([this](bool ok) {
        if (m_state == State::Unavailable || locationHealth().isOffline(m_root)) {
            if (ok)
                reloadSoon(); // answering again: list it properly
            return false;
        }
        if (!ok)
            locationHealth().reportTrouble(m_root, LocationKind(m_rootKind), QStringLiteral("a folder could not be listed"));
        return ok;
    });
    // A poll that never comes back is how a folder that is already shown
    // finds out its location went away.
    auto *watch = new QTimer(this);
    watch->setInterval(m_timing.pollMs);
    connect(watch, &QTimer::timeout, this, [this] {
        if (m_poller->busyForMs() >= m_timing.pollStuckMs)
            locationHealth().reportTrouble(m_root, LocationKind(m_rootKind), QStringLiteral("a folder listing is stuck"));
    });
    watch->start();
}

void NetworkFolder::reloadSoon()
{
    if (m_reloading)
        return;
    m_reloading = true;
    // Not from inside our own call stack: the reload replaces this object.
    QTimer::singleShot(0, parent(), [reload = m_model.reload] { reload(); });
}

QString NetworkFolder::locationName() const
{
    const QString name = QFileInfo(m_root.isEmpty() ? m_folder : m_root).fileName();
    return name.isEmpty() ? tr("This location") : name;
}

} // namespace crow

#include "moc_NetworkFolder.cpp" // own object file: using one class never pulls in the others
