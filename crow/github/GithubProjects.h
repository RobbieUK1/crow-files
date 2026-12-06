#pragma once

// crow-files: GitHub projects (spec: "GitHub projects (phase 7)").
//
// The folder tree under ~/GitHub is the master copy of how the owner's
// projects are organised. This reads that tree and the owner's project list
// (through the GitHub CLI, `gh`), and works out what GitHub should show:
// one topic per folder a project sits in, the archived flag for the Archive
// folder, and an index page. Step 1 only reads and plans; nothing here
// writes to GitHub.

#include <QDateTime>
#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>

#include <optional>

namespace crow::github {

// ~/.config/crow-files/github.toml (CROW_GITHUB_FILE for tests).
QString configPath();
// ~/.local/share/crow-files/github-state.json (CROW_GITHUB_STATE for tests).
QString statePath();
// The GitHub CLI: CROW_GH (a stand-in, for tests) or "gh".
QString ghProgram();

struct Config
{
    QString root;                  // ~/GitHub
    QString unsorted = QStringLiteral("Unsorted");
    QString archive = QStringLiteral("Archived");   // a folder of this name, at any level
    QString indexRepo = QStringLiteral("GitHub-Index");
    bool enabled = false;          // Preferences' switch: Crow Files' menus and the service
    QString error;                 // set when the file couldn't be used (defaults kept)

    static Config defaults();
    // A missing file gives the defaults; a broken one gives the defaults and an error.
    static Config load(const QString &file);
};

struct Repo
{
    QString fullName;   // "owner/name", as GitHub spells it
    QString owner;
    QString name;
    QString description;
    QString url;
    bool isPrivate = false;
    bool archived = false;
    bool fork = false;
    QStringList topics;
};

struct Account
{
    QString login;
    QList<Repo> repos;
    QString error;      // empty when the list was read

    const Repo *find(const QString &fullName) const;
};

// Runs `gh` (blocking: for the command and the service's worker, never a UI thread).
Account fetchAccount(int timeoutMs = 60000);
// Parses `gh repo list --json …` output (exposed for tests).
QList<Repo> parseRepoList(const QByteArray &json, QString *error);

enum class FolderKind { Clone, StandIn };

struct Placed
{
    QString path;        // absolute
    FolderKind kind = FolderKind::Clone;
    QString repo;        // "owner/name", or empty for a clone not from GitHub
    QStringList groups;  // folder names between the home folder and this one
};

struct Tree
{
    bool rootExists = false;
    QList<Placed> projects;
    QStringList groups;    // every group folder, relative to the home folder
    QStringList problems;
};

Tree scan(const Config &config);

// "Bar widgets" → "bar-widgets"; empty when the name gives no topic.
QString topicFor(const QString &folderName);
// "https://github.com/o/n.git", "git@github.com:o/n" … → "o/n"; empty if not GitHub.
QString repoFromUrl(const QString &url);
// The origin URL of a downloaded copy, read from its git config.
QString originUrl(const QString &cloneDir);
// The project a stand-in names, or empty (with *error) if its file is broken.
QString readStandIn(const QString &dir, QString *error = nullptr);

// Which topics the helper added to each project ("owner/name" lowercased).
struct State
{
    QHash<QString, QStringList> added;

    static State load(const QString &file);
    bool save(const QString &file, QString *error = nullptr) const;
};

struct Change
{
    QString repo;
    QString path;
    QStringList addTopics;
    QStringList removeTopics;
    QStringList topics;            // the full list GitHub should end up with
    std::optional<bool> archived;  // set when the flag should change
};

struct Plan
{
    QList<Change> changes;
    QStringList missing;    // the owner's projects not in the tree ("owner/name")
    QStringList notYours;   // folders whose project isn't the owner's
    QStringList problems;
};

Plan makePlan(const Config &config, const Tree &tree, const Account &account, const State &state);

struct FillResult
{
    QStringList created;   // new stand-in folders
    QStringList problems;
};

// Makes a stand-in for every project in plan.missing: in Unsorted, or in
// Archive if it's archived on GitHub. Never touches an existing folder.
FillResult fill(const Config &config, const Plan &plan, const Account &account);

// The index page's README text.
QString indexMarkdown(const Config &config, const Tree &tree, const Account &account);

// --- Writing to GitHub (step 2) ---------------------------------------------
// Blocking, through `gh api`: for the command and the service, never a UI thread.

struct ApplyResult
{
    QStringList done;     // "name: add topics x, y" …
    QStringList failed;   // "name: why"
};

// Makes the plan's changes on GitHub: un-archive, then topics, then archive.
// With `only` set (a project name), changes that project alone. The state
// (topics the helper added) is updated and saved after each project.
ApplyResult apply(const Plan &plan, State &state, const QString &stateFile, const QString &only = {});

// Describes one change in words ("add topics x; archive").
QString describe(const Change &change);

enum class IndexOutcome { Unchanged, Created, Updated, Failed };

// Writes the index page's README to the owner's private index project,
// making the project (private) if it doesn't exist. Refuses to write to a
// public project of that name, since the page lists private projects.
IndexOutcome updateIndex(const Config &config, const Account &account, const QString &markdown, QString *error);

// --- Downloads (step 3) -----------------------------------------------------

// Every stand-in at or under `path` (a stand-in, or a folder of them), in name order.
QStringList standInsUnder(const QString &path);

// Replaces a stand-in with the downloaded project (`gh repo clone`). The
// project goes to a hidden folder beside it first, and takes the stand-in's
// place only once complete; a stand-in holding anything else is left alone.
bool download(const QString &standIn, QString *error, int timeoutMs = 30 * 60 * 1000);

// Turns a downloaded project back into a stand-in, the copy going to the
// trash. Refused if anything in it isn't on GitHub: uncommitted or untracked
// changes, commits not pushed, stashes.
bool removeDownload(const QString &clone, QString *error);

// Moves a copy of a project made elsewhere into the GitHub folder, in place
// of its stand-in (step 4). The whole folder moves as it is, with anything
// in it not yet on GitHub; only on the same disk (a rename, nothing copied).
// On success *target is where it now lives.
bool moveIn(const Config &config, const QString &copy, QString *target, QString *error);

// "https://github.com/owner/name" for a stand-in or a downloaded project.
QString projectUrl(const QString &dir);

// How the service's last look at GitHub went (github-status.json, beside
// the state file), for the sidebar's mark on the GitHub folder.
struct SyncStatus
{
    QDateTime when;          // invalid: never ran
    bool reached = false;    // GitHub answered
    QString problem;         // why not, or the first thing that failed
    int needsLook = 0;       // folders with a problem (see `plan`)

    static QString path();
    static SyncStatus load(const QString &file);
    bool save(const QString &file) const;
};

// What Crow Files' menus need to know about each project folder without
// asking GitHub: written by the service after each look (and by
// `visibility`), beside the state file. Keyed by the folder's path.
struct ProjectInfo
{
    QString repo;
    QString url;
    bool isPrivate = false;
    bool archived = false;
};
QString projectsCachePath();
QHash<QString, ProjectInfo> loadProjectsCache(const QString &file);
bool saveProjectsCache(const QString &file, const QHash<QString, ProjectInfo> &projects);
QHash<QString, ProjectInfo> projectsFrom(const Tree &tree, const Account &account);

// Makes a project public or private on GitHub. Refused for an archived
// project (GitHub keeps those read-only).
bool setVisibility(const QString &repo, bool makePublic, QString *error);

// Renames a project on GitHub (its address changes; GitHub forwards the old
// one), then follows here: the stand-in's note or the download's link, the
// folder's name when it matched the old name, and the helper's notes.
struct RenameResult
{
    QString oldRepo, newRepo;   // "owner/name"
    QString dir;                // where the folder now is
    QString note;               // anything the owner should know
};
bool isValidProjectName(const QString &name);
bool renameProject(const QString &dir, const QString &newName, RenameResult *result, QString *error);

// Sets `enabled` in github.toml, changing only that line (or adding it).
bool setEnabled(const QString &file, bool enabled, QString *error);

} // namespace crow::github
