#pragma once

// crow-files: what Preferences → Crow Files controls (phase 6 step 1):
// the background thumbnail service (its status, the pause switch, "check
// now", the watched folders) and the Omarchy bar widget.
//
// Watched folders and the pause switch live in locations.toml, which the
// owner may have commented by hand: changes are made to just the lines
// involved (a [[watch]] block added, removed or its `paused` line set), the
// result is parsed before it's written, and crow-thumbd picks it up live.
// Status comes from crow-thumbd over D-Bus, asked without waiting.

#include <QObject>
#include <QProcess>
#include <QString>
#include <QTimer>
#include <QVariantList>

#include <functional>

namespace crow {

class CrowControl : public QObject
{
    Q_OBJECT
    // The service answered its last status request.
    Q_PROPERTY(bool serviceRunning READ serviceRunning NOTIFY statusChanged)
    Q_PROPERTY(bool paused READ paused NOTIFY statusChanged)
    // One line: "idle", "making thumbnails: 120 waiting", "paused"…
    Q_PROPERTY(QString summary READ summary NOTIFY statusChanged)
    // [{ path, display, files, queued, paused, offline }], from the file,
    // with the service's numbers where it has them.
    Q_PROPERTY(QVariantList watches READ watches NOTIFY statusChanged)
    Q_PROPERTY(bool barAvailable READ barAvailable CONSTANT)
    Q_PROPERTY(bool barWidget READ barWidget NOTIFY barChanged)
    Q_PROPERTY(bool barBusy READ barBusy NOTIFY barChanged)
    // The last thing that went wrong, for Preferences to show; "" = fine.
    Q_PROPERTY(QString problem READ problem NOTIFY problemChanged)
    Q_PROPERTY(QString locationsPath READ locationsPath CONSTANT)
    // Phase 7: GitHub projects (GithubFeature.h).
    Q_PROPERTY(QObject *github READ github CONSTANT)
    // Permanent network drives (phase 8).
    Q_PROPERTY(QObject *networkDrives READ networkDrives CONSTANT)
    // Crow Files' own version ("0.7") and build ("build 95 · db56b22").
    Q_PROPERTY(QString version READ version CONSTANT)
    Q_PROPERTY(QString build READ build CONSTANT)

public:
    static CrowControl &instance();
    CrowControl(const QString &locationsPath, QObject *parent = nullptr);

    bool serviceRunning() const { return m_running; }
    bool paused() const { return m_paused; }
    QString summary() const { return m_summary; }
    QVariantList watches() const;
    bool barAvailable() const;
    bool barWidget() const;
    bool barBusy() const { return m_barProcess != nullptr; }
    QString problem() const { return m_problem; }
    QString locationsPath() const { return m_path; }

    // Asks the service for its status (Preferences does, while it's open).
    QObject *github() const;
    QObject *networkDrives() const;
    static QString version();
    static QString build();
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void setPaused(bool paused);
    Q_INVOKABLE void scanNow();
    // "" when done, or what went wrong (also in `problem`).
    Q_INVOKABLE QString addWatch(const QString &path);
    Q_INVOKABLE QString removeWatch(const QString &path);
    Q_INVOKABLE QString setWatchPaused(const QString &path, bool paused);
    // Runs crow-files-bar install / remove (it backs up the bar settings).
    Q_INVOKABLE void setBarWidget(bool on);

    // The edits, on the file's text: false and *error when they can't be
    // made or the result wouldn't be a valid file. For tests too.
    static bool addWatchText(QByteArray &text, const QString &path, QString *error);
    static bool removeWatchText(QByteArray &text, const QString &path, QString *error);
    static bool setWatchPausedText(QByteArray &text, const QString &path, bool paused, QString *error);
    static bool setPausedText(QByteArray &text, bool paused, QString *error);

    // For tests: status as crow-thumbd's JSON would give it.
    void applyStatus(const QByteArray &json);

Q_SIGNALS:
    void statusChanged();
    void barChanged();
    void problemChanged();

private:
    QString edit(const std::function<bool(QByteArray &, QString *)> &change);
    void setProblem(const QString &problem);

    QString m_path;
    bool m_running = false;
    bool m_paused = false;
    QString m_summary;
    QVariantList m_serviceWatches;
    QString m_problem;
    QProcess *m_barProcess = nullptr;
    bool m_asking = false;
};

} // namespace crow
