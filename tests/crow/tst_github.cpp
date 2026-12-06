// crow-files: GitHub projects, step 1 (spec: "GitHub projects (phase 7)").
// Everything runs in a temp folder against a stand-in `gh` script; nothing
// here reaches GitHub.

#include "GithubProjects.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>

using namespace crow::github;

namespace {

void writeFile(const QString &path, const QByteArray &text)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(text);
}

void makeClone(const QString &dir, const QString &url)
{
    writeFile(dir + QStringLiteral("/.git/config"),
              QStringLiteral("[core]\n\tbare = false\n[remote \"upstream\"]\n\turl = https://github.com/other/x.git\n"
                             "[remote \"origin\"]\n\turl = %1\n\tfetch = +refs/heads/*:refs/remotes/origin/*\n")
                  .arg(url).toUtf8());
    writeFile(dir + QStringLiteral("/README.md"), "hello\n");
}

void makeStandIn(const QString &dir, const QString &repo)
{
    writeFile(dir + QStringLiteral("/.crow-github"), QStringLiteral("repo = \"%1\"\n").arg(repo).toUtf8());
}

Repo repo(const QString &name, QStringList topics = {}, bool archived = false)
{
    Repo r;
    r.owner = QStringLiteral("me");
    r.name = name;
    r.fullName = QStringLiteral("me/") + name;
    r.url = QStringLiteral("https://github.com/me/") + name;
    r.topics = topics;
    r.archived = archived;
    r.isPrivate = true;
    return r;
}

const Change *changeFor(const Plan &plan, const QString &name)
{
    for (const Change &c : plan.changes)
        if (c.repo.endsWith(QLatin1Char('/') + name))
            return &c;
    return nullptr;
}


// A stand-in gh for the writing side: records every call (and its input) in
// calls.log, keeps the index project's state in files, and fails on "broken".
QString makeFakeGh(const QTemporaryDir &tmp)
{
    const QString gh = tmp.filePath(QStringLiteral("gh"));
    QFile::remove(gh);
    if (!QFile::copy(QStringLiteral(CROW_FAKE_GH), gh))
        qFatal("couldn't copy the stand-in gh");
    QFile::setPermissions(gh, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return gh;
}

QStringList calls(const QTemporaryDir &tmp)
{
    QFile f(tmp.filePath(QStringLiteral("calls.log")));
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(f.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
}


bool git(const QString &dir, const QStringList &args)
{
    QProcess p;
    p.setWorkingDirectory(dir);
    p.start(QStringLiteral("git"), QStringList { QStringLiteral("-c"), QStringLiteral("user.name=t"),
                                                 QStringLiteral("-c"), QStringLiteral("user.email=t@t") } + args);
    return p.waitForFinished(30000) && p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
}

// A local project with one commit, to stand in for one on GitHub.
QString makeBare(const QTemporaryDir &tmp)
{
    const QString work = tmp.filePath(QStringLiteral("seed"));
    const QString bare = tmp.filePath(QStringLiteral("remote.git"));
    QDir().mkpath(work);
    writeFile(work + QStringLiteral("/main.c"), "int main(void) { return 0; }\n");
    if (!git(work, { QStringLiteral("init"), QStringLiteral("--quiet"), QStringLiteral("-b"), QStringLiteral("main") })
        || !git(work, { QStringLiteral("add"), QStringLiteral(".") })
        || !git(work, { QStringLiteral("commit"), QStringLiteral("--quiet"), QStringLiteral("-m"), QStringLiteral("first") })
        || !git(tmp.path(), { QStringLiteral("clone"), QStringLiteral("--quiet"), QStringLiteral("--bare"), work, bare }))
        qFatal("couldn't make the test project");
    return bare;
}

} // namespace

class TestGithub : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void topics_data()
    {
        QTest::addColumn<QString>("folder");
        QTest::addColumn<QString>("topic");
        QTest::newRow("plain") << "Omarchy" << "omarchy";
        QTest::newRow("spaces") << "Bar widgets" << "bar-widgets";
        QTest::newRow("symbols") << "  TV & Cast!! " << "tv-cast";
        QTest::newRow("accents") << "Café Apps" << "cafe-apps";
        QTest::newRow("digits") << "2026 Tools" << "2026-tools";
        QTest::newRow("nothing") << "★★" << "";
        QTest::newRow("long") << QString(60, QLatin1Char('a')) << QString(50, QLatin1Char('a'));
    }
    void topics()
    {
        QFETCH(QString, folder);
        QFETCH(QString, topic);
        QCOMPARE(topicFor(folder), topic);
    }

    void urls_data()
    {
        QTest::addColumn<QString>("url");
        QTest::addColumn<QString>("repo");
        QTest::newRow("https") << "https://github.com/me/snapkey.git" << "me/snapkey";
        QTest::newRow("https no .git") << "https://github.com/me/snapkey" << "me/snapkey";
        QTest::newRow("trailing slash") << "https://github.com/me/snapkey/" << "me/snapkey";
        QTest::newRow("user in https") << "https://me@github.com/me/omarchy.theme.git" << "me/omarchy.theme";
        QTest::newRow("scp") << "git@github.com:me/Crow-Files.git" << "me/Crow-Files";
        QTest::newRow("ssh") << "ssh://git@github.com/me/x" << "me/x";
        QTest::newRow("not github") << "https://gitlab.com/me/x.git" << "";
        QTest::newRow("lookalike") << "https://github.com.evil/me/x" << "";
        QTest::newRow("local") << "/srv/git/x.git" << "";
    }
    void urls()
    {
        QFETCH(QString, url);
        QFETCH(QString, repo);
        QCOMPARE(repoFromUrl(url), repo);
    }

    void config()
    {
        QTemporaryDir tmp;
        const QString file = tmp.filePath(QStringLiteral("github.toml"));
        QCOMPARE(Config::load(file).root, QDir::homePath() + QStringLiteral("/GitHub"));
        QVERIFY(Config::load(file).error.isEmpty());

        writeFile(file, "root = \"~/Code\"\narchive = \"Old\"\nindex_repo = \"Projects\"\n");
        Config c = Config::load(file);
        QVERIFY2(c.error.isEmpty(), qPrintable(c.error));
        QCOMPARE(c.root, QDir::homePath() + QStringLiteral("/Code"));
        QCOMPARE(c.archive, QStringLiteral("Old"));
        QCOMPARE(c.unsorted, QStringLiteral("Unsorted"));
        QCOMPARE(c.indexRepo, QStringLiteral("Projects"));

        writeFile(file, "root = \"~/Code\"\nshelf = \"x\"\n");
        c = Config::load(file);
        QVERIFY(c.error.contains(QStringLiteral("line 2")));
        QCOMPARE(c.root, QDir::homePath() + QStringLiteral("/GitHub"));   // defaults kept

        writeFile(file, "archive = \"Unsorted\"\n");
        QVERIFY(!Config::load(file).error.isEmpty());
        writeFile(file, "root = [\n");
        QVERIFY(!Config::load(file).error.isEmpty());
    }

    void scanFindsProjectsGroupsAndProblems()
    {
        QTemporaryDir tmp;
        Config config = Config::defaults();
        config.root = tmp.filePath(QStringLiteral("GitHub"));
        QVERIFY(!scan(config).rootExists);

        const QString r = config.root;
        makeClone(r + QStringLiteral("/Omarchy/Bar widgets/snapkey"), QStringLiteral("git@github.com:me/snapkey.git"));
        makeStandIn(r + QStringLiteral("/Unsorted/wallpaper"), QStringLiteral("me/wallpaper"));
        makeClone(r + QStringLiteral("/omanta"), QStringLiteral("https://github.com/someone/omanta.git"));
        makeClone(r + QStringLiteral("/Omarchy/notes"), QStringLiteral("/srv/git/notes.git"));
        writeFile(r + QStringLiteral("/Omarchy/Bar widgets/snapkey/vendor/lib/.git/config"), "[remote \"origin\"]\nurl = https://github.com/x/lib\n");
        makeStandIn(r + QStringLiteral("/Omarchy/Bar widgets/snapkey/lost"), QStringLiteral("me/lost"));   // dropped in by mistake
        writeFile(r + QStringLiteral("/Broken/thing/.crow-github"), "repo = 12\n");
        QDir().mkpath(r + QStringLiteral("/Empty group"));
        QDir().mkpath(r + QStringLiteral("/.hidden/x"));

        const Tree tree = scan(config);
        QVERIFY(tree.rootExists);
        QCOMPARE(tree.projects.size(), 4);
        auto find = [&](const QString &name) -> const Placed * {
            for (const Placed &p : tree.projects)
                if (p.path.endsWith(QLatin1Char('/') + name))
                    return &p;
            return nullptr;
        };
        QVERIFY(find(QStringLiteral("snapkey")));
        QCOMPARE(find(QStringLiteral("snapkey"))->repo, QStringLiteral("me/snapkey"));
        QCOMPARE(find(QStringLiteral("snapkey"))->groups, (QStringList { QStringLiteral("Omarchy"), QStringLiteral("Bar widgets") }));
        QCOMPARE(find(QStringLiteral("snapkey"))->kind, FolderKind::Clone);
        QCOMPARE(find(QStringLiteral("wallpaper"))->kind, FolderKind::StandIn);
        QCOMPARE(find(QStringLiteral("wallpaper"))->repo, QStringLiteral("me/wallpaper"));
        QCOMPARE(find(QStringLiteral("omanta"))->repo, QStringLiteral("someone/omanta"));
        QVERIFY(find(QStringLiteral("notes"))->repo.isEmpty());
        QVERIFY(!find(QStringLiteral("lib")));      // inside a project: its own business
        QVERIFY(tree.groups.contains(QStringLiteral("Empty group")));
        QVERIFY(!tree.groups.contains(QStringLiteral(".hidden")));
        QCOMPARE(tree.problems.size(), 2);
        QVERIFY(tree.problems.join('\n').contains(QStringLiteral("lost is inside the project")));
        QVERIFY(tree.problems.join('\n').contains(QStringLiteral("no project named")));
    }

    void planTopicsArchiveAndProblems()
    {
        QTemporaryDir tmp;
        Config config = Config::defaults();
        config.root = tmp.filePath(QStringLiteral("GitHub"));
        const QString r = config.root;

        Account account;
        account.login = QStringLiteral("me");
        account.repos = {
            repo(QStringLiteral("snapkey"), { QStringLiteral("hyprland"), QStringLiteral("omarchy") }),
            repo(QStringLiteral("moved"), { QStringLiteral("linux"), QStringLiteral("old-folder") }),
            repo(QStringLiteral("filed"), { QStringLiteral("omarchy") }),
            repo(QStringLiteral("unsorted")),
            repo(QStringLiteral("retired"), { QStringLiteral("tools") }),
            repo(QStringLiteral("revived"), {}, true),
            repo(QStringLiteral("old-driver"), { QStringLiteral("usb") }),
            repo(QStringLiteral("twice")),
            repo(QStringLiteral("starry")),
            repo(QStringLiteral("crowded"), [] { QStringList t; for (int i = 0; i < 20; ++i) t << QStringLiteral("t%1").arg(i); return t; }()),
            repo(QStringLiteral("nowhere")),
            repo(QStringLiteral("GitHub-Index")),
        };
        makeClone(r + QStringLiteral("/Omarchy/Bar widgets/snapkey"), QStringLiteral("https://github.com/me/snapkey"));
        makeStandIn(r + QStringLiteral("/Omarchy/moved"), QStringLiteral("me/moved"));
        makeStandIn(r + QStringLiteral("/Omarchy/filed"), QStringLiteral("me/filed"));
        makeStandIn(r + QStringLiteral("/Unsorted/unsorted"), QStringLiteral("ME/Unsorted"));   // GitHub names ignore case
        makeStandIn(r + QStringLiteral("/Archived/Tools/retired"), QStringLiteral("me/retired"));
        makeStandIn(r + QStringLiteral("/Tools/revived"), QStringLiteral("me/revived"));
        makeStandIn(r + QStringLiteral("/Linux/Archived/old-driver"), QStringLiteral("me/old-driver"));   // inside a subject
        makeStandIn(r + QStringLiteral("/A/twice"), QStringLiteral("me/twice"));
        makeClone(r + QStringLiteral("/B/twice"), QStringLiteral("https://github.com/me/twice.git"));
        makeStandIn(r + QStringLiteral("/★★/starry"), QStringLiteral("me/starry"));
        makeStandIn(r + QStringLiteral("/More/crowded"), QStringLiteral("me/crowded"));
        makeStandIn(r + QStringLiteral("/gone"), QStringLiteral("me/gone"));
        makeClone(r + QStringLiteral("/omanta"), QStringLiteral("https://github.com/someone/omanta.git"));

        State state;
        state.added.insert(QStringLiteral("me/moved"), { QStringLiteral("old-folder") });
        state.added.insert(QStringLiteral("me/filed"), { QStringLiteral("gone-by-hand") });

        const Plan plan = makePlan(config, scan(config), account, state);

        // The owner's topic "omarchy" stays; the folders add one new topic.
        const Change *c = changeFor(plan, QStringLiteral("snapkey"));
        QVERIFY(c);
        QCOMPARE(c->addTopics, QStringList { QStringLiteral("bar-widgets") });
        QVERIFY(c->removeTopics.isEmpty());
        QCOMPARE(c->topics, (QStringList { QStringLiteral("hyprland"), QStringLiteral("omarchy"), QStringLiteral("bar-widgets") }));
        QVERIFY(!c->archived);

        // A topic the helper added goes when the project moves; the owner's stays.
        c = changeFor(plan, QStringLiteral("moved"));
        QVERIFY(c);
        QCOMPARE(c->removeTopics, QStringList { QStringLiteral("old-folder") });
        QCOMPARE(c->addTopics, QStringList { QStringLiteral("omarchy") });
        QCOMPARE(c->topics, (QStringList { QStringLiteral("linux"), QStringLiteral("omarchy") }));

        // Already right, and Unsorted gives no topic: nothing to do.
        QVERIFY(!changeFor(plan, QStringLiteral("filed")));
        QVERIFY(!changeFor(plan, QStringLiteral("unsorted")));

        // Archive: archived, topics left as they were.
        c = changeFor(plan, QStringLiteral("retired"));
        QVERIFY(c);
        QCOMPARE(c->archived, std::optional<bool>(true));
        QVERIFY(c->addTopics.isEmpty() && c->removeTopics.isEmpty());

        // An Archived folder inside a subject archives too, topics left alone.
        c = changeFor(plan, QStringLiteral("old-driver"));
        QVERIFY(c);
        QCOMPARE(c->archived, std::optional<bool>(true));
        QVERIFY(c->addTopics.isEmpty() && c->removeTopics.isEmpty());

        // Out of Archive: un-archived and filed.
        c = changeFor(plan, QStringLiteral("revived"));
        QVERIFY(c);
        QCOMPARE(c->archived, std::optional<bool>(false));
        QCOMPARE(c->addTopics, QStringList { QStringLiteral("tools") });

        // Problems change nothing.
        for (const char *name : { "twice", "starry", "crowded" })
            QVERIFY2(!changeFor(plan, QString::fromLatin1(name)), name);
        const QString problems = plan.problems.join('\n');
        QVERIFY(problems.contains(QStringLiteral("twice is in more than one place")));
        QVERIFY(problems.contains(QStringLiteral("gives no GitHub topic")));
        QVERIFY(problems.contains(QStringLiteral("crowded would have 21 topics")));
        QVERIFY(problems.contains(QStringLiteral("me/gone isn't on GitHub")));

        QCOMPARE(plan.missing, QStringList { QStringLiteral("me/nowhere") });   // not the index's own project
        QCOMPARE(plan.notYours.size(), 1);
        QVERIFY(plan.notYours.first().contains(QStringLiteral("someone/omanta")));
    }

    void fillMakesStandIns()
    {
        QTemporaryDir tmp;
        Config config = Config::defaults();
        config.root = tmp.filePath(QStringLiteral("GitHub"));
        Account account;
        account.login = QStringLiteral("me");
        account.repos = { repo(QStringLiteral("one")), repo(QStringLiteral("old"), {}, true), repo(QStringLiteral("taken")) };
        QDir().mkpath(config.root + QStringLiteral("/Unsorted/taken"));   // someone else's folder by that name
        writeFile(config.root + QStringLiteral("/Unsorted/taken/mine.txt"), "keep\n");

        Plan plan = makePlan(config, scan(config), account, State {});
        QCOMPARE(plan.missing.size(), 3);
        const FillResult result = fill(config, plan, account);
        QCOMPARE(result.created.size(), 2);
        QCOMPARE(readStandIn(config.root + QStringLiteral("/Unsorted/one")), QStringLiteral("me/one"));
        QCOMPARE(readStandIn(config.root + QStringLiteral("/Archived/old")), QStringLiteral("me/old"));
        QCOMPARE(result.problems.size(), 1);
        QVERIFY(QFileInfo(config.root + QStringLiteral("/Archived")).isDir());
        QVERIFY(QFile::exists(config.root + QStringLiteral("/Unsorted/taken/mine.txt")));
        QVERIFY(!QFile::exists(config.root + QStringLiteral("/Unsorted/taken/.crow-github")));

        // Filled: nothing missing but "taken", and old (archived, in Archive) needs no change.
        plan = makePlan(config, scan(config), account, State {});
        QCOMPARE(plan.missing, QStringList { QStringLiteral("me/taken") });
        QVERIFY(plan.changes.isEmpty());
        QCOMPARE(fill(config, plan, account).created.size(), 0);
    }

    void stateRoundTrip()
    {
        QTemporaryDir tmp;
        const QString file = tmp.filePath(QStringLiteral("deep/state.json"));
        State state;
        state.added.insert(QStringLiteral("me/a"), { QStringLiteral("x"), QStringLiteral("y") });
        QVERIFY(state.save(file));
        QCOMPARE(State::load(file).added.value(QStringLiteral("me/a")), (QStringList { QStringLiteral("x"), QStringLiteral("y") }));
        QVERIFY(State::load(tmp.filePath(QStringLiteral("none.json"))).added.isEmpty());
    }

    void index()
    {
        QTemporaryDir tmp;
        Config config = Config::defaults();
        config.root = tmp.filePath(QStringLiteral("GitHub"));
        Account account;
        account.login = QStringLiteral("me");
        Repo a = repo(QStringLiteral("snapkey"));
        a.description = QStringLiteral("Keys *and* [things]");
        a.isPrivate = false;
        account.repos = { a, repo(QStringLiteral("loose")), repo(QStringLiteral("old"), {}, true), repo(QStringLiteral("wall")) };
        makeStandIn(config.root + QStringLiteral("/Omarchy/Bar widgets/snapkey"), QStringLiteral("me/snapkey"));
        makeStandIn(config.root + QStringLiteral("/loose"), QStringLiteral("me/loose"));
        makeStandIn(config.root + QStringLiteral("/Archived/old"), QStringLiteral("me/old"));
        makeStandIn(config.root + QStringLiteral("/Unsorted/wall"), QStringLiteral("me/wall"));
        makeClone(config.root + QStringLiteral("/omanta"), QStringLiteral("https://github.com/someone/omanta.git"));
        QDir().mkpath(config.root + QStringLiteral("/Empty"));

        const QString md = indexMarkdown(config, scan(config), account);
        QVERIFY(md.startsWith(QStringLiteral("# My GitHub projects")));
        QVERIFY(md.contains(QStringLiteral("## Not in a folder\n\n- [loose](https://github.com/me/loose) · *private*")));
        QVERIFY(md.contains(QStringLiteral("## Omarchy · [on GitHub](https://github.com/me?tab=repositories&q=topic%3Aomarchy)")));
        QVERIFY(md.contains(QStringLiteral("### Omarchy › Bar widgets · [on GitHub](https://github.com/me?tab=repositories&q=topic%3Abar-widgets)")));
        QVERIFY(md.contains(QStringLiteral("- [snapkey](https://github.com/me/snapkey) — Keys \\*and\\* \\[things\\] · *public*")));
        QVERIFY(md.contains(QStringLiteral("## Archived\n\n- [old](https://github.com/me/old) · *private, archived*")));
        QVERIFY(md.contains(QStringLiteral("## Unsorted\n\n")));
        QVERIFY(!md.contains(QStringLiteral("omanta")));   // not the owner's
        QVERIFY(!md.contains(QStringLiteral("Empty")));
        QVERIFY(!md.contains(QStringLiteral("\n\n\n")));
        QVERIFY(md.contains(QStringLiteral("topic%3Aomarchy)\n\n### Omarchy")));
        QVERIFY(md.indexOf(QStringLiteral("## Archived")) < md.indexOf(QStringLiteral("## Omarchy")));   // alphabetical
    }

    void fetchThroughGh()
    {
        QTemporaryDir tmp;
        const QString gh = tmp.filePath(QStringLiteral("gh"));
        writeFile(gh,
                  "#!/bin/sh\n"
                  "case \"$1 $2\" in\n"
                  "  'api user') echo me ;;\n"
                  "  'repo list') [ \"$3\" = me ] || exit 3\n"
                  "    echo '[{\"nameWithOwner\":\"me/a\",\"name\":\"a\",\"owner\":{\"login\":\"me\"},\"description\":\"\",\"url\":\"https://github.com/me/a\","
                  "\"isPrivate\":true,\"isArchived\":false,\"isFork\":false,\"repositoryTopics\":[{\"name\":\"x\"}]},"
                  "{\"nameWithOwner\":\"me/b\",\"name\":\"b\",\"owner\":{\"login\":\"me\"},\"description\":null,\"url\":\"https://github.com/me/b\","
                  "\"isPrivate\":false,\"isArchived\":true,\"isFork\":true,\"repositoryTopics\":null}]' ;;\n"
                  "  *) exit 4 ;;\n"
                  "esac\n");
        QFile::setPermissions(gh, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        qputenv("CROW_GH", gh.toUtf8());
        Account account = fetchAccount(10000);
        QVERIFY2(account.error.isEmpty(), qPrintable(account.error));
        QCOMPARE(account.login, QStringLiteral("me"));
        QCOMPARE(account.repos.size(), 2);
        QCOMPARE(account.repos.at(0).topics, QStringList { QStringLiteral("x") });
        QVERIFY(account.repos.at(1).archived && account.repos.at(1).fork && !account.repos.at(1).isPrivate);
        QVERIFY(account.find(QStringLiteral("ME/B")));

        writeFile(gh, "#!/bin/sh\necho 'To get started with GitHub CLI, please run:  gh auth login' >&2\nexit 4\n");
        account = fetchAccount(10000);
        QVERIFY(account.error.contains(QStringLiteral("not signed in")));

        qputenv("CROW_GH", tmp.filePath(QStringLiteral("no-such-gh")).toUtf8());
        QVERIFY(fetchAccount(10000).error.contains(QStringLiteral("isn't installed")));
        qunsetenv("CROW_GH");
    }

    void applyWritesTopicsAndArchive()
    {
        QTemporaryDir tmp;
        qputenv("CROW_GH", makeFakeGh(tmp).toUtf8());
        Config config = Config::defaults();
        config.root = tmp.filePath(QStringLiteral("GitHub"));
        const QString r = config.root;
        Account account;
        account.login = QStringLiteral("me");
        account.repos = {
            repo(QStringLiteral("vinyl"), { QStringLiteral("music") }),
            repo(QStringLiteral("moved"), { QStringLiteral("linux"), QStringLiteral("old-folder") }),
            repo(QStringLiteral("retired")),
            repo(QStringLiteral("revived"), {}, true),
            repo(QStringLiteral("broken")),
        };
        makeStandIn(r + QStringLiteral("/Android/Deprecated/vinyl"), QStringLiteral("me/vinyl"));
        makeStandIn(r + QStringLiteral("/Linux/moved"), QStringLiteral("me/moved"));
        makeStandIn(r + QStringLiteral("/Archived/retired"), QStringLiteral("me/retired"));
        makeStandIn(r + QStringLiteral("/Tools/revived"), QStringLiteral("me/revived"));
        makeStandIn(r + QStringLiteral("/Tools/broken"), QStringLiteral("me/broken"));
        const QString stateFile = tmp.filePath(QStringLiteral("state.json"));
        State state;
        state.added.insert(QStringLiteral("me/moved"), { QStringLiteral("old-folder") });
        state.save(stateFile);

        // One project only.
        Plan plan = makePlan(config, scan(config), account, state);
        ApplyResult result = apply(plan, state, stateFile, QStringLiteral("vinyl"));
        QCOMPARE(result.done, QStringList { QStringLiteral("vinyl: add topics android, deprecated") });
        QVERIFY(result.failed.isEmpty());
        QCOMPARE(calls(tmp), QStringList { QStringLiteral("api -X PUT repos/me/vinyl/topics --input - "
                                                          "{\"names\":[\"music\",\"android\",\"deprecated\"]}") });
        QCOMPARE(State::load(stateFile).added.value(QStringLiteral("me/vinyl")),
                 (QStringList { QStringLiteral("android"), QStringLiteral("deprecated") }));

        // The rest.
        QFile::remove(tmp.filePath(QStringLiteral("calls.log")));
        account.repos[0].topics = { QStringLiteral("music"), QStringLiteral("android"), QStringLiteral("deprecated") };
        plan = makePlan(config, scan(config), account, state);
        result = apply(plan, state, stateFile);
        const QStringList log = calls(tmp);
        QVERIFY(!log.join('\n').contains(QStringLiteral("vinyl")));   // already done
        QVERIFY(log.contains(QStringLiteral("api -X PUT repos/me/moved/topics --input - {\"names\":[\"linux\"]}")));
        QVERIFY(log.contains(QStringLiteral("api -X PATCH repos/me/retired --input - {\"archived\":true}")));
        const int unarchive = log.indexOf(QStringLiteral("api -X PATCH repos/me/revived --input - {\"archived\":false}"));
        const int topics = log.indexOf(QStringLiteral("api -X PUT repos/me/revived/topics --input - {\"names\":[\"tools\"]}"));
        QVERIFY(unarchive >= 0 && topics > unarchive);   // un-archived first: archived projects are read-only
        QCOMPARE(result.failed.size(), 1);
        QVERIFY(result.failed.first().startsWith(QStringLiteral("broken: couldn't change topics")));

        const State saved = State::load(stateFile);
        QVERIFY(saved.added.value(QStringLiteral("me/moved")).isEmpty());   // "linux" was the owner's
        QCOMPARE(saved.added.value(QStringLiteral("me/revived")), QStringList { QStringLiteral("tools") });
        QVERIFY(!saved.added.contains(QStringLiteral("me/broken")));
        qunsetenv("CROW_GH");
    }

    void indexPage()
    {
        QTemporaryDir tmp;
        qputenv("CROW_GH", makeFakeGh(tmp).toUtf8());
        Config config = Config::defaults();
        Account account;
        account.login = QStringLiteral("me");
        QString error;

        QCOMPARE(updateIndex(config, account, QStringLiteral("# One\n"), &error), IndexOutcome::Created);
        QStringList log = calls(tmp);
        QCOMPARE(log.size(), 3);   // look, make (private), write
        QVERIFY(log.at(1).startsWith(QStringLiteral("api -X POST user/repos --input - ")));
        QVERIFY(log.at(1).contains(QStringLiteral("\"private\":true")));
        QVERIFY(log.at(2).startsWith(QStringLiteral("api -X PUT repos/me/GitHub-Index/contents/README.md")));
        QVERIFY(!log.at(2).contains(QStringLiteral("\"sha\"")));

        QCOMPARE(updateIndex(config, account, QStringLiteral("# One\n"), &error), IndexOutcome::Unchanged);
        QCOMPARE(calls(tmp).size(), 5);   // look, read: no write

        QCOMPARE(updateIndex(config, account, QStringLiteral("# Two\n"), &error), IndexOutcome::Updated);
        QVERIFY(calls(tmp).last().contains(QStringLiteral("\"sha\":\"abc123\"")));

        // A public project of that name is never written to.
        writeFile(tmp.filePath(QStringLiteral("index-public")), "");
        QCOMPARE(updateIndex(config, account, QStringLiteral("# Three\n"), &error), IndexOutcome::Failed);
        QVERIFY(error.contains(QStringLiteral("isn't private")));
        QVERIFY(!calls(tmp).last().contains(QStringLiteral("PUT")));
        qunsetenv("CROW_GH");
    }

    void standInsUnderAFolder()
    {
        QTemporaryDir tmp;
        const QString r = tmp.filePath(QStringLiteral("GitHub"));
        makeStandIn(r + QStringLiteral("/Omarchy/b"), QStringLiteral("me/b"));
        makeStandIn(r + QStringLiteral("/Omarchy/Themes/a"), QStringLiteral("me/a"));
        makeClone(r + QStringLiteral("/Omarchy/c"), QStringLiteral("https://github.com/me/c"));
        makeStandIn(r + QStringLiteral("/Omarchy/c/inside"), QStringLiteral("me/inside"));   // not inside projects
        makeStandIn(r + QStringLiteral("/Omarchy/.hidden"), QStringLiteral("me/hidden"));
        QCOMPARE(standInsUnder(r + QStringLiteral("/Omarchy")),
                 (QStringList { r + QStringLiteral("/Omarchy/b"), r + QStringLiteral("/Omarchy/Themes/a") }));
        QCOMPARE(standInsUnder(r + QStringLiteral("/Omarchy/b/")), QStringList { r + QStringLiteral("/Omarchy/b") });
        QVERIFY(standInsUnder(r + QStringLiteral("/Omarchy/c")).isEmpty());
        QCOMPARE(projectUrl(r + QStringLiteral("/Omarchy/b")), QStringLiteral("https://github.com/me/b"));
        QCOMPARE(projectUrl(r + QStringLiteral("/Omarchy/c")), QStringLiteral("https://github.com/me/c"));
        QVERIFY(projectUrl(r + QStringLiteral("/Omarchy")).isEmpty());
    }

    void downloadAndRemove()
    {
        // In the build folder, not /tmp: on the home folder's disk, the trash is
        // $XDG_DATA_HOME/Trash (set below, inside this folder), as for ~/GitHub.
        QTemporaryDir tmp(QCoreApplication::applicationDirPath() + QStringLiteral("/tst_github-XXXXXX"));
        qputenv("CROW_GH", makeFakeGh(tmp).toUtf8());
        qputenv("FAKE_GH_BARE", makeBare(tmp).toUtf8());
        QDir().mkpath(tmp.filePath(QStringLiteral("data")));   // as ~/.local/share always is
        qputenv("XDG_DATA_HOME", tmp.filePath(QStringLiteral("data")).toUtf8());   // the trash used below
        const QString dir = tmp.filePath(QStringLiteral("GitHub/Tools/proj"));
        makeStandIn(dir, QStringLiteral("me/proj"));
        QString error;

        QVERIFY2(download(dir, &error), qPrintable(error));
        QVERIFY(QFile::exists(dir + QStringLiteral("/main.c")));
        QCOMPARE(repoFromUrl(originUrl(dir)), QStringLiteral("me/proj"));
        QVERIFY(!QFile::exists(dir + QStringLiteral("/.crow-github")));
        QCOMPARE(QDir(tmp.filePath(QStringLiteral("GitHub/Tools"))).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot),
                 QStringList { QStringLiteral("proj") });   // nothing left beside it

        // Not downloadable: a failed download leaves the stand-in as it was.
        const QString bad = tmp.filePath(QStringLiteral("GitHub/Tools/fail"));
        makeStandIn(bad, QStringLiteral("me/fail"));
        QVERIFY(!download(bad, &error));
        QVERIFY(error.contains(QStringLiteral("Could not resolve")));
        QCOMPARE(readStandIn(bad), QStringLiteral("me/fail"));
        QCOMPARE(QDir(tmp.filePath(QStringLiteral("GitHub/Tools"))).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot),
                 (QStringList { QStringLiteral("fail"), QStringLiteral("proj") }));
        // A stand-in holding the owner's own files is left alone.
        writeFile(bad + QStringLiteral("/notes.txt"), "mine\n");
        QVERIFY(!download(bad, &error));
        QVERIFY(error.contains(QStringLiteral("other things")));

        // Removing: refused while anything isn't on GitHub.
        writeFile(dir + QStringLiteral("/main.c"), "changed\n");
        QVERIFY(!removeDownload(dir, &error));
        QVERIFY(error.contains(QStringLiteral("changes that aren't on GitHub")));
        QVERIFY(git(dir, { QStringLiteral("commit"), QStringLiteral("--quiet"), QStringLiteral("-am"), QStringLiteral("two") }));
        QVERIFY(!removeDownload(dir, &error));
        QVERIFY(error.contains(QStringLiteral("commits")));
        QVERIFY(git(dir, { QStringLiteral("push"), QStringLiteral("--quiet"), QStringLiteral("origin"), QStringLiteral("main") }));
        writeFile(dir + QStringLiteral("/scratch.txt"), "x\n");
        QVERIFY(git(dir, { QStringLiteral("stash"), QStringLiteral("--quiet"), QStringLiteral("-u") }));
        QVERIFY(!removeDownload(dir, &error));
        QVERIFY(error.contains(QStringLiteral("stashes")));
        QVERIFY(git(dir, { QStringLiteral("stash"), QStringLiteral("drop"), QStringLiteral("--quiet") }));

        // Everything is on GitHub: back to a stand-in, the copy in the trash.
        QVERIFY2(removeDownload(dir, &error), qPrintable(error));
        QCOMPARE(readStandIn(dir), QStringLiteral("me/proj"));
        QCOMPARE(QDir(dir).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot), QStringList { QStringLiteral(".crow-github") });
        QVERIFY(QFile::exists(tmp.filePath(QStringLiteral("data/Trash/files/proj/main.c"))));   // its own name: easy to restore
        QVERIFY(!removeDownload(dir, &error));   // a stand-in isn't a download
        qunsetenv("CROW_GH");
        qunsetenv("FAKE_GH_BARE");
    }

    void switchOnAndOff()
    {
        QTemporaryDir tmp;
        const QString file = tmp.filePath(QStringLiteral("github.toml"));
        QString error;
        QVERIFY(!Config::load(file).enabled);
        QVERIFY(setEnabled(file, true, &error));
        QVERIFY(Config::load(file).enabled);
        QVERIFY(Config::load(file).error.isEmpty());

        writeFile(file, "# mine\nroot = \"~/Code\"   # where\nenabled = true\n");
        QVERIFY(setEnabled(file, false, &error));
        QFile f(file);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QCOMPARE(f.readAll(), QByteArray("# mine\nroot = \"~/Code\"   # where\nenabled = false\n"));
        QVERIFY(!Config::load(file).enabled);

        writeFile(file, "enabled = \"yes\"\n");
        QVERIFY(!Config::load(file).error.isEmpty());
        writeFile(file, "root = [\n");
        QVERIFY(!setEnabled(file, true, &error));   // a broken file is never overwritten
    }

    void moveInReplacesTheStandIn()
    {
        QTemporaryDir tmp(QCoreApplication::applicationDirPath() + QStringLiteral("/tst_github-XXXXXX"));
        Config config = Config::defaults();
        config.root = tmp.filePath(QStringLiteral("GitHub"));
        const QString standIn = config.root + QStringLiteral("/Omarchy/Themes/theme");
        makeStandIn(standIn, QStringLiteral("me/theme"));
        const QString copy = tmp.filePath(QStringLiteral("elsewhere/my-theme"));   // any folder name
        makeClone(copy, QStringLiteral("git@github.com:me/theme.git"));
        writeFile(copy + QStringLiteral("/unsaved.txt"), "work in progress\n");
        QString target, error;

        QVERIFY2(moveIn(config, copy, &target, &error), qPrintable(error));
        QCOMPARE(target, standIn);
        QVERIFY(!QFileInfo::exists(copy));
        QVERIFY(QFile::exists(standIn + QStringLiteral("/unsaved.txt")));   // moved as it was
        QVERIFY(!QFile::exists(standIn + QStringLiteral("/.crow-github")));
        QCOMPARE(QDir(config.root + QStringLiteral("/Omarchy/Themes")).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot),
                 QStringList { QStringLiteral("theme") });

        // A second copy of the same project: refused.
        makeClone(tmp.filePath(QStringLiteral("other/theme")), QStringLiteral("https://github.com/me/theme"));
        QVERIFY(!moveIn(config, tmp.filePath(QStringLiteral("other/theme")), &target, &error));
        QVERIFY(error.contains(QStringLiteral("already has a downloaded copy")));
        // No stand-in, not from GitHub, already inside, a stand-in holding files: refused, nothing moved.
        makeClone(tmp.filePath(QStringLiteral("x/unknown")), QStringLiteral("https://github.com/me/unknown"));
        QVERIFY(!moveIn(config, tmp.filePath(QStringLiteral("x/unknown")), &target, &error));
        QVERIFY(error.contains(QStringLiteral("no stand-in")));
        makeClone(tmp.filePath(QStringLiteral("x/local")), QStringLiteral("/srv/git/local.git"));
        QVERIFY(!moveIn(config, tmp.filePath(QStringLiteral("x/local")), &target, &error));
        QVERIFY(!moveIn(config, standIn, &target, &error));
        QVERIFY(error.contains(QStringLiteral("already in")));
        makeStandIn(config.root + QStringLiteral("/Unsorted/busy"), QStringLiteral("me/busy"));
        writeFile(config.root + QStringLiteral("/Unsorted/busy/notes.txt"), "mine\n");
        makeClone(tmp.filePath(QStringLiteral("x/busy")), QStringLiteral("https://github.com/me/busy"));
        QVERIFY(!moveIn(config, tmp.filePath(QStringLiteral("x/busy")), &target, &error));
        QVERIFY(error.contains(QStringLiteral("other things")));
        QVERIFY(QFileInfo::exists(tmp.filePath(QStringLiteral("x/busy/.git"))));
    }

    void visibility()
    {
        QTemporaryDir tmp;
        qputenv("CROW_GH", makeFakeGh(tmp).toUtf8());
        QString error;
        QVERIFY2(setVisibility(QStringLiteral("me/secret"), true, &error), qPrintable(error));
        QVERIFY(calls(tmp).contains(QStringLiteral("api -X PATCH repos/me/secret --input - {\"visibility\":\"public\"}")));
        QFile::remove(tmp.filePath(QStringLiteral("calls.log")));
        QVERIFY(setVisibility(QStringLiteral("me/secret"), false, &error));   // already private: nothing sent
        QVERIFY(!calls(tmp).join('\n').contains(QStringLiteral("PATCH")));
        QVERIFY(!setVisibility(QStringLiteral("me/frozen"), true, &error));
        QVERIFY(error.contains(QStringLiteral("archived")));
        QVERIFY(!calls(tmp).join('\n').contains(QStringLiteral("PATCH")));

        const QString file = tmp.filePath(QStringLiteral("p.json"));
        QHash<QString, ProjectInfo> projects { { QStringLiteral("/x/a"), ProjectInfo { QStringLiteral("me/a"), QStringLiteral("https://github.com/me/a"), true, false } } };
        QVERIFY(saveProjectsCache(file, projects));
        const auto back = loadProjectsCache(file);
        QCOMPARE(back.size(), 1);
        QCOMPARE(back.value(QStringLiteral("/x/a")).repo, QStringLiteral("me/a"));
        QVERIFY(back.value(QStringLiteral("/x/a")).isPrivate);
    }

    void renameFollowsHere()
    {
        QTemporaryDir tmp(QCoreApplication::applicationDirPath() + QStringLiteral("/tst_github-XXXXXX"));
        qputenv("CROW_GH", makeFakeGh(tmp).toUtf8());
        const QByteArray savedState = qgetenv("CROW_GITHUB_STATE");
        qputenv("CROW_GITHUB_STATE", tmp.filePath(QStringLiteral("state.json")).toUtf8());
        auto restore = qScopeGuard([&] { qputenv("CROW_GITHUB_STATE", savedState); });
        const QString root = tmp.filePath(QStringLiteral("GitHub"));

        // A stand-in named after its project: note, folder and helper's notes follow.
        const QString tool = root + QStringLiteral("/Linux/tool");
        makeStandIn(tool, QStringLiteral("me/tool"));
        State state;
        state.added.insert(QStringLiteral("me/tool"), { QStringLiteral("linux") });
        state.save(statePath());
        saveProjectsCache(projectsCachePath(), { { tool, ProjectInfo { QStringLiteral("me/tool"), QStringLiteral("https://github.com/me/tool"), true, false } } });
        RenameResult r;
        QString error;
        QVERIFY2(renameProject(tool, QStringLiteral("better-tool"), &r, &error), qPrintable(error));
        QVERIFY(calls(tmp).contains(QStringLiteral("api -X PATCH repos/me/tool --input - {\"name\":\"better-tool\"}")));
        QCOMPARE(r.newRepo, QStringLiteral("me/better-tool"));
        QCOMPARE(r.dir, root + QStringLiteral("/Linux/better-tool"));
        QVERIFY(!QFileInfo::exists(tool));
        QCOMPARE(readStandIn(r.dir), QStringLiteral("me/better-tool"));
        QCOMPARE(State::load(statePath()).added.value(QStringLiteral("me/better-tool")), QStringList { QStringLiteral("linux") });
        QVERIFY(!State::load(statePath()).added.contains(QStringLiteral("me/tool")));
        const auto cache = loadProjectsCache(projectsCachePath());
        QCOMPARE(cache.value(r.dir).url, QStringLiteral("https://github.com/me/better-tool"));
        QVERIFY(cache.value(r.dir).isPrivate);
        QVERIFY(!cache.contains(tool));

        // A download: its link follows, in the same form (ssh stays ssh).
        const QString proj = root + QStringLiteral("/Linux/proj");
        QDir().mkpath(proj);
        QVERIFY(git(proj, { QStringLiteral("init"), QStringLiteral("--quiet") }));
        QVERIFY(git(proj, { QStringLiteral("remote"), QStringLiteral("add"), QStringLiteral("origin"), QStringLiteral("git@github.com:me/proj.git") }));
        QVERIFY2(renameProject(proj, QStringLiteral("proj2"), &r, &error), qPrintable(error));
        QCOMPARE(originUrl(root + QStringLiteral("/Linux/proj2")), QStringLiteral("git@github.com:me/proj2.git"));

        // A folder with a name of its own keeps it; so does one whose new name is taken here.
        const QString own = root + QStringLiteral("/Linux/my-theme");
        makeStandIn(own, QStringLiteral("me/theme"));
        QVERIFY(renameProject(own, QStringLiteral("theme2"), &r, &error));
        QCOMPARE(r.dir, own);
        QCOMPARE(readStandIn(own), QStringLiteral("me/theme2"));
        makeStandIn(root + QStringLiteral("/Linux/a"), QStringLiteral("me/a"));
        QDir().mkpath(root + QStringLiteral("/Linux/b"));
        QVERIFY(renameProject(root + QStringLiteral("/Linux/a"), QStringLiteral("b"), &r, &error));
        QCOMPARE(r.dir, root + QStringLiteral("/Linux/a"));
        QVERIFY(r.note.contains(QStringLiteral("already a folder called b")));

        // Refused, with nothing sent: a bad name, an archived project; and a name GitHub won't take.
        QFile::remove(tmp.filePath(QStringLiteral("calls.log")));
        QVERIFY(!renameProject(root + QStringLiteral("/Linux/a"), QStringLiteral("has space"), &r, &error));
        QVERIFY(error.contains(QStringLiteral("no spaces")));
        QVERIFY(calls(tmp).isEmpty());
        QVERIFY(!isValidProjectName(QStringLiteral("x.git")) && !isValidProjectName(QStringLiteral("..")) && isValidProjectName(QStringLiteral("a.b_c-1")));
        makeStandIn(root + QStringLiteral("/Archived/frozen"), QStringLiteral("me/frozen"));
        QVERIFY(!renameProject(root + QStringLiteral("/Archived/frozen"), QStringLiteral("thawed"), &r, &error));
        QVERIFY(error.contains(QStringLiteral("archived")));
        QVERIFY(!calls(tmp).join('\n').contains(QStringLiteral("PATCH")));
        makeStandIn(root + QStringLiteral("/Linux/broken"), QStringLiteral("me/broken"));
        QVERIFY(!renameProject(root + QStringLiteral("/Linux/broken"), QStringLiteral("fixed"), &r, &error));
        QVERIFY(error.contains(QStringLiteral("already has a project called fixed")));
        QCOMPARE(readStandIn(root + QStringLiteral("/Linux/broken")), QStringLiteral("me/broken"));   // untouched
    }

    void gitNeverLeavesTheProject()
    {
        // A folder whose .git is broken, inside another git project: renaming
        // or removing it must not touch the project around it.
        QTemporaryDir tmp(QCoreApplication::applicationDirPath() + QStringLiteral("/tst_github-XXXXXX"));
        qputenv("CROW_GH", makeFakeGh(tmp).toUtf8());
        const QByteArray savedState = qgetenv("CROW_GITHUB_STATE");
        qputenv("CROW_GITHUB_STATE", tmp.filePath(QStringLiteral("state.json")).toUtf8());
        auto restore = qScopeGuard([&] { qputenv("CROW_GITHUB_STATE", savedState); });
        const QString outer = tmp.filePath(QStringLiteral("outer"));
        QDir().mkpath(outer);
        QVERIFY(git(outer, { QStringLiteral("init"), QStringLiteral("--quiet") }));
        QVERIFY(git(outer, { QStringLiteral("remote"), QStringLiteral("add"), QStringLiteral("origin"), QStringLiteral("https://github.com/me/outer.git") }));
        const QString inner = outer + QStringLiteral("/GitHub/broken-copy");
        makeClone(inner, QStringLiteral("https://github.com/me/inner.git"));   // .git holds only a config file
        RenameResult r;
        QString error;
        QVERIFY(renameProject(inner, QStringLiteral("inner2"), &r, &error));   // renamed on GitHub…
        QVERIFY(r.note.contains(QStringLiteral("couldn't update the download's link")));   // …but not here
        QCOMPARE(originUrl(outer), QStringLiteral("https://github.com/me/outer.git"));   // the project around it: untouched
        QVERIFY(!removeDownload(inner, &error));
        QVERIFY(QFileInfo::exists(inner + QStringLiteral("/README.md")));
    }
};

QTEST_GUILESS_MAIN(TestGithub)
#include "tst_github.moc"
