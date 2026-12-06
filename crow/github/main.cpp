// crow-files: crow-github, the GitHub projects helper (spec: "GitHub projects").
// status / plan / index only read; fill makes stand-in folders; apply and
// watch (the background service) write to GitHub.

#include "GithubProjects.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileSystemWatcher>
#include <QLockFile>
#include <QProcess>
#include <QStandardPaths>
#include <QTextStream>
#include <QTimer>

#include <climits>
#include <memory>

using namespace crow::github;

namespace {

QTextStream &out()
{
    static QTextStream s(stdout);
    return s;
}

QTextStream &err()
{
    static QTextStream s(stderr);
    return s;
}

void usage(QTextStream &s)
{
    s << "Usage: crow-github COMMAND\n\n"
         "Keeps your GitHub projects in folders under ~/GitHub.\n\n"
         "  status   what's in the folder, and what's missing from it\n"
         "  fill     make a stand-in folder for each project not there yet\n"
         "           (in Unsorted, or Archived for archived projects)\n"
         "  plan     what would change on GitHub (nothing is changed)\n"
         "  index    the index page's text\n"
         "  apply [PROJECT]\n"
         "           make the changes on GitHub; with a project name, only\n"
         "           that project (and the index page is left alone)\n"
         "  watch    keep GitHub in step: follows moves in the folder and new\n"
         "           projects on GitHub (run by the crow-github service)\n"
         "  download FOLDER…\n"
         "           download the projects these stand-ins are for (a folder of\n"
         "           stand-ins: every one in it)\n"
         "  remove-download FOLDER…\n"
         "           turn downloaded projects back into stand-ins (the copy goes\n"
         "           to the trash; refused if anything isn't on GitHub yet)\n"
         "  move-in FOLDER…\n"
         "           move copies of your projects made elsewhere into the folder,\n"
         "           each in place of its stand-in (as they are, nothing lost)\n"
         "  visibility FOLDER public|private\n"
         "           make a project public or private on GitHub\n"
         "  rename FOLDER NEW-NAME\n"
         "           rename a project on GitHub (and its folder here)\n"
         "  open FOLDER\n"
         "           open the project's page on GitHub\n\n"
         "Settings: " << configPath() << "\n";
}

void list(const QString &heading, const QStringList &items, int limit = -1)
{
    if (items.isEmpty())
        return;
    out() << "\n" << heading << " (" << items.size() << "):\n";
    int shown = 0;
    for (const QString &item : items) {
        if (limit >= 0 && shown++ >= limit) {
            out() << "  … and " << (items.size() - limit) << " more\n";
            break;
        }
        out() << "  " << item << "\n";
    }
}

QString now() { return QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss")); }

// One run of the whole job: stand-ins for new projects, changes, the index.
// Returns false when GitHub couldn't be reached at all.
bool syncOnce(bool quietWhenNothing, bool needsSwitch = false)
{
    const Config config = Config::load(configPath());
    if (!config.error.isEmpty()) {
        err() << "crow-github: " << config.error << "\n";
        return false;
    }
    if (needsSwitch && !config.enabled) {
        out() << now() << " GitHub Projects is switched off in Preferences: nothing done\n";
        return true;
    }
    SyncStatus status;
    status.when = QDateTime::currentDateTime();
    const Account account = fetchAccount();
    if (!account.error.isEmpty()) {
        err() << "crow-github: " << account.error << "\n";
        status.problem = account.error;
        status.save(SyncStatus::path());
        return false;
    }
    status.reached = true;
    State state = State::load(statePath());
    Tree tree = scan(config);
    Plan plan = makePlan(config, tree, account, state);
    if (tree.rootExists && !plan.missing.isEmpty()) {
        const FillResult filled = fill(config, plan, account);
        for (const QString &dir : filled.created)
            out() << now() << " new on GitHub, put in " << QDir(config.root).relativeFilePath(dir) << "\n";
        for (const QString &p : filled.problems)
            err() << now() << " " << p << "\n";
        tree = scan(config);
        plan = makePlan(config, tree, account, state);
    }
    if (!tree.rootExists) {
        err() << now() << " " << config.root << " doesn't exist: nothing to do\n";
        status.problem = config.root + QStringLiteral(" doesn't exist");
        status.save(SyncStatus::path());
        return true;
    }
    const ApplyResult applied = apply(plan, state, statePath());
    for (const QString &d : applied.done)
        out() << now() << " " << d << "\n";
    for (const QString &f : applied.failed)
        err() << now() << " " << f << "\n";
    QString error;
    switch (updateIndex(config, account, indexMarkdown(config, tree, account), &error)) {
    case IndexOutcome::Unchanged:
        if (!quietWhenNothing)
            out() << now() << " index page already up to date\n";
        break;
    case IndexOutcome::Created:
        out() << now() << " index page made: https://github.com/" << account.login << "/" << config.indexRepo << "\n";
        break;
    case IndexOutcome::Updated:
        out() << now() << " index page updated\n";
        break;
    case IndexOutcome::Failed:
        err() << now() << " index page: " << error << "\n";
        break;
    }
    if (!applied.failed.isEmpty())
        status.problem = applied.failed.first();
    else if (!error.isEmpty())
        status.problem = QStringLiteral("index page: ") + error;
    status.needsLook = int(plan.problems.size());
    status.save(SyncStatus::path());
    saveProjectsCache(projectsCachePath(), projectsFrom(tree, account));
    if (applied.done.isEmpty() && applied.failed.isEmpty() && !quietWhenNothing)
        out() << now() << " nothing to change on GitHub\n";
    return true;
}

// The service: a look after every quiet spell following a change in the
// folder tree, and one every 10 minutes for changes on GitHub's side.
class Watcher : public QObject
{
public:
    Watcher()
    {
        m_settle.setSingleShot(true);
        m_settle.setInterval(qEnvironmentVariableIntValue("CROW_GITHUB_SETTLE_MS") > 0
                                 ? qEnvironmentVariableIntValue("CROW_GITHUB_SETTLE_MS") : 15000);
        connect(&m_settle, &QTimer::timeout, this, &Watcher::run);
        m_periodic.setInterval(10 * 60 * 1000);
        connect(&m_periodic, &QTimer::timeout, this, &Watcher::run);
        connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, [this] { m_settle.start(); });
        m_periodic.start();
        QTimer::singleShot(0, this, &Watcher::run);
    }

private:
    void run()
    {
        m_settle.stop();
        syncOnce(true, true);
        out().flush();
        err().flush();
        watchFolders();
    }

    // Every group folder (where things get dropped) and the home folder itself.
    void watchFolders()
    {
        const Config config = Config::load(configPath());
        const Tree tree = scan(config);
        QStringList dirs;
        if (tree.rootExists) {
            dirs << config.root;
            for (const QString &g : tree.groups)
                dirs << config.root + QLatin1Char('/') + g;
        } else {
            dirs << QFileInfo(config.root).absolutePath();   // wait for it to appear
        }
        const QStringList old = m_watcher.directories();
        if (!old.isEmpty())
            m_watcher.removePaths(old);
        m_watcher.addPaths(dirs);
    }

    QFileSystemWatcher m_watcher;
    QTimer m_settle;
    QTimer m_periodic;
};

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("crow-github"));
    const QStringList args = app.arguments().mid(1);
    const QString command = args.value(0);
    const QStringList commands { QStringLiteral("status"), QStringLiteral("fill"), QStringLiteral("plan"),
                                 QStringLiteral("index"), QStringLiteral("apply"), QStringLiteral("watch"),
                                 QStringLiteral("download"), QStringLiteral("remove-download"), QStringLiteral("open"),
                                 QStringLiteral("move-in"), QStringLiteral("visibility"), QStringLiteral("rename") };
    if (command == QLatin1String("--help") || command == QLatin1String("-h")) {
        usage(out());
        return 0;
    }
    const bool takesFolders = command == QLatin1String("download") || command == QLatin1String("remove-download")
                              || command == QLatin1String("move-in");
    const int allowed = command == QLatin1String("apply") || command == QLatin1String("open") ? 2
                        : command == QLatin1String("visibility") || command == QLatin1String("rename") ? 3
                        : takesFolders ? INT_MAX : 1;
    const int needed = takesFolders || command == QLatin1String("open") ? 2 : 1;
    if ((command == QLatin1String("rename") && args.size() != 3)
        || (command == QLatin1String("visibility") && args.size() != 3)) {
        usage(err());
        return 2;
    }
    if (command == QLatin1String("visibility")
        && (args.size() != 3 || (args.at(2) != QLatin1String("public") && args.at(2) != QLatin1String("private")))) {
        usage(err());
        return 2;
    }
    if (!commands.contains(command) || args.size() > allowed || args.size() < needed) {
        if (!command.isEmpty())
            err() << "crow-github: unknown command \"" << args.join(QLatin1Char(' ')) << "\"\n\n";
        usage(err());
        return 2;
    }

    // Only one crow-github changes things at a time (the service, or a command).
    std::unique_ptr<QLockFile> lock;
    if (command == QLatin1String("fill") || command == QLatin1String("apply") || command == QLatin1String("watch")) {
        const QString runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
        lock = std::make_unique<QLockFile>(QStringLiteral("%1/crow-github-%2.lock").arg(
            runtime.isEmpty() ? QDir::tempPath() : runtime,
            QString::number(qHash(statePath()), 16)));
        lock->setStaleLockTime(0);
        if (!lock->tryLock(command == QLatin1String("watch") ? 0 : 60000)) {
            err() << "crow-github: "
                  << (command == QLatin1String("watch")
                          ? "another crow-github is already at work"
                          : "the crow-github service (or another crow-github) is at work; the service makes the changes itself")
                  << "\n";
            return 1;
        }
    }

    if (command == QLatin1String("open")) {
        const QString url = projectUrl(QFileInfo(args.at(1)).absoluteFilePath());
        if (url.isEmpty()) {
            err() << "crow-github: " << args.at(1) << " isn't a GitHub project folder\n";
            return 1;
        }
        out() << url << "\n";
        return QProcess::startDetached(QStringLiteral("xdg-open"), { url }) ? 0 : 1;
    }

    if (command == QLatin1String("download")) {
        QStringList targets;
        for (const QString &arg : args.mid(1))
            for (const QString &s : standInsUnder(QFileInfo(arg).absoluteFilePath()))
                if (!targets.contains(s))
                    targets << s;
        if (targets.isEmpty()) {
            out() << "Nothing to download: everything there is already downloaded.\n";
            return 0;
        }
        int done = 0;
        QStringList failed;
        for (int i = 0; i < targets.size(); ++i) {
            const QString name = QFileInfo(targets.at(i)).fileName();
            out() << "Downloading " << (i + 1) << " of " << targets.size() << ": " << name << "…\n";
            out().flush();
            QString error;
            if (download(targets.at(i), &error))
                ++done;
            else
                failed << QStringLiteral("%1 (%2)").arg(name, error);
        }
        if (failed.isEmpty())
            out() << "Downloaded " << done << (done == 1 ? " project.\n" : " projects.\n");
        else
            out() << "Downloaded " << done << " of " << targets.size() << ". Couldn't download " << failed.join(QStringLiteral("; ")) << ".\n";
        return failed.isEmpty() ? 0 : 1;
    }

    if (command == QLatin1String("rename")) {
        const QString oldName = QFileInfo(args.at(1)).fileName();
        out() << "Renaming " << oldName << " to " << args.at(2) << " on GitHub…\n";
        out().flush();
        RenameResult result;
        QString error;
        if (!renameProject(args.at(1), args.at(2), &result, &error)) {
            out() << "Couldn't rename " << oldName << ": " << error << "\n";
            return 1;
        }
        out() << "Renamed to " << result.newRepo.section(QLatin1Char('/'), 1) << ": https://github.com/" << result.newRepo
              << (result.note.isEmpty() ? QString() : QStringLiteral(" (") + result.note + QLatin1Char(')')) << "\n";
        return 0;
    }

    if (command == QLatin1String("visibility")) {
        const QString dir = QDir::cleanPath(QFileInfo(args.at(1)).absoluteFilePath());
        const QString url = projectUrl(dir);
        if (url.isEmpty()) {
            err() << "crow-github: " << args.at(1) << " isn't a GitHub project folder\n";
            return 1;
        }
        const QString repo = url.mid(QStringLiteral("https://github.com/").size());
        const bool makePublic = args.at(2) == QLatin1String("public");
        const QString name = repo.section(QLatin1Char('/'), 1);
        out() << (makePublic ? "Making " : "Making ") << name << (makePublic ? " public…\n" : " private…\n");
        out().flush();
        QString error;
        if (!setVisibility(repo, makePublic, &error)) {
            out() << "Couldn't change " << name << ": " << error << "\n";
            return 1;
        }
        // The menus see the change at once, without waiting for the service.
        QHash<QString, ProjectInfo> cache = loadProjectsCache(projectsCachePath());
        ProjectInfo info = cache.value(dir, ProjectInfo { repo, url, !makePublic, false });
        info.isPrivate = !makePublic;
        cache.insert(dir, info);
        saveProjectsCache(projectsCachePath(), cache);
        out() << name << " is now " << (makePublic ? "public: " : "private: ") << url << "\n";
        return 0;
    }

    if (command == QLatin1String("move-in")) {
        const Config config = Config::load(configPath());
        if (!config.error.isEmpty()) {
            err() << "crow-github: " << config.error << "\n";
            return 1;
        }
        bool ok = true;
        for (const QString &arg : args.mid(1)) {
            QString target, error;
            if (moveIn(config, arg, &target, &error)) {
                out() << "Moved " << QDir::cleanPath(QFileInfo(arg).absoluteFilePath()) << " to "
                      << QDir(config.root).dirName() << "/" << QDir(config.root).relativeFilePath(target) << "\n";
            } else {
                err() << "Not moved: " << error << "\n";
                ok = false;
            }
        }
        return ok ? 0 : 1;
    }

    if (command == QLatin1String("remove-download")) {
        int done = 0;
        QStringList failed;
        const QStringList folders = args.mid(1);
        for (int i = 0; i < folders.size(); ++i) {
            const QString dir = QFileInfo(folders.at(i)).absoluteFilePath();
            out() << "Checking " << QFileInfo(dir).fileName() << " against GitHub…\n";
            out().flush();
            QString error;
            if (removeDownload(dir, &error))
                ++done;
            else
                failed << error;
        }
        if (failed.isEmpty())
            out() << "Removed " << done << (done == 1 ? " download" : " downloads") << " (kept on GitHub; the copies are in the trash).\n";
        else
            out() << (done ? QStringLiteral("Removed %1. ").arg(done) : QString()) << "Kept: " << failed.join(QStringLiteral("; ")) << ".\n";
        return failed.isEmpty() ? 0 : 1;
    }

    if (command == QLatin1String("watch")) {
        out() << now() << " watching " << Config::load(configPath()).root << "\n";
        out().flush();
        Watcher watcher;
        return app.exec();
    }
    if (command == QLatin1String("apply") && args.size() == 1)
        return syncOnce(false) ? 0 : 1;

    const Config config = Config::load(configPath());
    if (!config.error.isEmpty()) {
        err() << "crow-github: " << config.error << "\n";
        return 1;
    }
    const Account account = fetchAccount();
    if (!account.error.isEmpty()) {
        err() << "crow-github: " << account.error << "\n";
        return 1;
    }
    if (command == QLatin1String("fill") && !QDir().mkpath(config.root)) {
        err() << "crow-github: couldn't make " << config.root << "\n";
        return 1;
    }
    Tree tree = scan(config);
    Plan plan = makePlan(config, tree, account, State::load(statePath()));
    const QDir root(config.root);

    if (command == QLatin1String("index")) {
        out() << indexMarkdown(config, tree, account);
        return 0;
    }

    if (command == QLatin1String("apply")) {
        const QString only = args.at(1);
        State state = State::load(statePath());
        bool known = false;
        for (const Placed &p : tree.projects)
            known = known || p.repo.section(QLatin1Char('/'), 1).compare(only, Qt::CaseInsensitive) == 0;
        if (!known) {
            err() << "crow-github: no project called \"" << only << "\" in " << config.root << "\n";
            return 1;
        }
        const ApplyResult applied = apply(plan, state, statePath(), only);
        for (const QString &d : applied.done)
            out() << "Changed on GitHub: " << d << "\n";
        for (const QString &f : applied.failed)
            err() << "Failed: " << f << "\n";
        if (applied.done.isEmpty() && applied.failed.isEmpty())
            out() << only << ": nothing to change.\n";
        return applied.failed.isEmpty() ? 0 : 1;
    }

    if (command == QLatin1String("fill")) {
        const FillResult filled = fill(config, plan, account);
        out() << "Made " << filled.created.size() << " stand-in folder"
              << (filled.created.size() == 1 ? "" : "s") << " in " << config.root << ".\n";
        QStringList made;
        for (const QString &dir : filled.created)
            made << root.relativeFilePath(dir);
        list(QStringLiteral("New"), made);
        list(QStringLiteral("Couldn't make"), filled.problems);
        if (!filled.problems.isEmpty())
            return 1;
        tree = scan(config);
        plan = makePlan(config, tree, account, State::load(statePath()));
        list(QStringLiteral("Needs a look"), plan.problems);
        return 0;
    }

    if (command == QLatin1String("status")) {
        int clones = 0, standIns = 0;
        for (const Placed &p : tree.projects)
            (p.kind == FolderKind::Clone ? clones : standIns)++;
        out() << "GitHub: " << account.login << ", " << account.repos.size() << " projects.\n";
        if (!tree.rootExists) {
            out() << config.root << " doesn't exist yet: run \"crow-github fill\" to make it.\n";
            return 0;
        }
        out() << config.root << ": " << clones << " downloaded, " << standIns << " stand-ins, "
              << tree.groups.size() << " folders.\n";
        list(QStringLiteral("Not in the folder yet (\"crow-github fill\" makes stand-ins)"), plan.missing, 15);
        list(QStringLiteral("Not yours (left alone)"), plan.notYours);
        list(QStringLiteral("Needs a look"), plan.problems);
        if (plan.missing.isEmpty() && plan.problems.isEmpty())
            out() << "\nEverything is filed.\n";
        return 0;
    }

    // plan
    if (plan.changes.isEmpty())
        out() << "Nothing would change on GitHub.\n";
    else
        out() << "On GitHub, " << plan.changes.size() << " project" << (plan.changes.size() == 1 ? "" : "s")
              << " would change (nothing has been changed):\n";
    for (const Change &c : plan.changes)
        out() << "  " << root.relativeFilePath(c.path) << ": " << describe(c) << "\n";
    list(QStringLiteral("Not in the folder yet"), plan.missing, 15);
    list(QStringLiteral("Needs a look (left unchanged)"), plan.problems);
    return 0;
}
