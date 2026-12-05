// crow-files: crow-github, the GitHub projects helper (spec: "GitHub projects").
// Step 1: reads ~/GitHub and the owner's project list and shows what it
// would do. The only thing it writes is stand-in folders (`fill`).

#include "GithubProjects.h"

#include <QCoreApplication>
#include <QDir>
#include <QTextStream>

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
         "           (in Unsorted, or Archive for archived projects)\n"
         "  plan     what would change on GitHub (nothing is changed)\n"
         "  index    the index page's text\n\n"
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

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("crow-github"));
    const QStringList args = app.arguments().mid(1);
    if (args.size() != 1 || args.first() == QLatin1String("--help") || args.first() == QLatin1String("-h")) {
        usage(args.isEmpty() || args.size() > 1 ? err() : out());
        return args.size() == 1 ? 0 : 2;
    }
    const QString command = args.first();
    if (command != QLatin1String("status") && command != QLatin1String("fill")
        && command != QLatin1String("plan") && command != QLatin1String("index")) {
        err() << "crow-github: unknown command \"" << command << "\"\n\n";
        usage(err());
        return 2;
    }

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
    for (const Change &c : plan.changes) {
        QStringList what;
        if (c.archived && !*c.archived)
            what << QStringLiteral("un-archive");
        if (!c.addTopics.isEmpty())
            what << QStringLiteral("add topics %1").arg(c.addTopics.join(QStringLiteral(", ")));
        if (!c.removeTopics.isEmpty())
            what << QStringLiteral("remove topics %1").arg(c.removeTopics.join(QStringLiteral(", ")));
        if (c.archived && *c.archived)
            what << QStringLiteral("archive");
        out() << "  " << root.relativeFilePath(c.path) << ": " << what.join(QStringLiteral("; ")) << "\n";
    }
    list(QStringLiteral("Not in the folder yet"), plan.missing, 15);
    list(QStringLiteral("Needs a look (left unchanged)"), plan.problems);
    return 0;
}
