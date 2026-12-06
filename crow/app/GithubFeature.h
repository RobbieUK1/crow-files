#pragma once

// crow-files: GitHub projects in Crow Files (spec: "GitHub projects", phase 7
// step 3). The Preferences switch, the right-click items in ~/GitHub
// (Download from GitHub, Remove Download, Open on GitHub) and the jobs they
// start. The work itself is done by the crow-github command, in its own
// process: nothing here touches the network or walks folders on the UI thread.

#include <QFileSystemWatcher>
#include <QObject>
#include <QProcess>
#include <QTimer>

#include "GithubProjects.h"
#include <QString>
#include <QVariantList>
#include <QVariantMap>

namespace crow {

struct MenuContext;

class GithubFeature : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool enabled READ enabled NOTIFY changed)
    Q_PROPERTY(bool available READ available CONSTANT)
    Q_PROPERTY(QString root READ root NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(QString problem READ problem NOTIFY changed)

public:
    static GithubFeature &instance();
    explicit GithubFeature(const QString &configFile, QObject *parent = nullptr);

    bool enabled() const { return m_enabled; }
    bool available() const;   // gh and crow-github installed
    QString root() const { return m_root; }
    bool busy() const { return m_job != nullptr; }
    QString problem() const { return m_problem; }

    // Inside the GitHub folder (and the feature on)?
    bool covers(const QString &path) const;

    // Turns the whole feature on or off: github.toml's `enabled`, the
    // crow-github service, and a sidebar bookmark for the folder.
    Q_INVOKABLE void setEnabled(bool on);

    // The GitHub items for a context menu ("file" or "folder"), as menu
    // entries of type "command" with keys "github/…".
    QVariantList menuEntries(const QString &menu, const MenuContext &context) const;
    // Runs one of them; returns a problem to show, or "".
    QString run(const QString &key, const MenuContext &context);

    // The program, for tests and the dev build: CROW_GITHUB_BIN, crow-github
    // on PATH, or the one built beside this app.
    static QString program();

    // Marks for a folder listing in the GitHub folder: which of these folders
    // are stand-ins (a cloud) and which downloaded projects. Checked on a
    // worker thread; the answer goes to model->crowSetIconHints(QVariantMap
    // name → icon name) if the model still shows `dir`.
    void markFolders(QObject *model, const QString &dir, const QStringList &folderNames) const;

    // The sidebar's mark for the GitHub folder (as SidebarStatus::info):
    // { level ("ok" / "offline" / "busy"), badge, tooltip }; empty when off.
    QVariantMap statusInfo() const;
    // Reads the service's notes again (off the UI thread): its last look and
    // the project list the menus use. Every 30 s, and after each job.
    Q_INVOKABLE void readStatus();
    // For tests: take a status as if just read.
    void setSyncStatus(const github::SyncStatus &status);
    // For tests: take the service's project list as if just read.
    void setProjects(const QHash<QString, github::ProjectInfo> &projects) { m_projects = projects; }

Q_SIGNALS:
    void changed();
    void busyChanged();
    // A line for the status bar ("Downloading 2 of 5: name…").
    void message(const QString &text);
    // A job ended; the folder it was started in.
    void jobFinished(const QString &folder);
    // The service's last look at GitHub changed (or grew older).
    void statusChanged();

private:
    void load();
    void setProblem(const QString &problem);
    void startJob(const QStringList &args, const QString &folder);
    void updateBookmark(bool on);

    QString m_configFile;
    QFileSystemWatcher m_watcher;
    bool m_enabled = false;
    QString m_root;
    QString m_problem;
    QProcess *m_job = nullptr;
    QString m_lastLine;
    QTimer m_statusTimer;
    github::SyncStatus m_status;
    bool m_statusRead = false;
    QHash<QString, github::ProjectInfo> m_projects;   // by folder path
};

} // namespace crow
