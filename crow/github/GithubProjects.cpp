#include "GithubProjects.h"

#include "CrowPaths.h"

#include <toml++/toml.hpp>

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStorageInfo>

#include <algorithm>
#include <functional>

namespace crow::github {

namespace {

constexpr const char *kStandInFile = ".crow-github";
constexpr int kMaxTopics = 20;   // GitHub's limit
constexpr int kMaxTopicLength = 50;
constexpr int kMaxDepth = 12;

QString key(const QString &fullName) { return fullName.toLower(); }

bool sameName(const QString &a, const QString &b) { return a.compare(b, Qt::CaseInsensitive) == 0; }

QString envOr(const char *name, const QString &fallback)
{
    const QString value = qEnvironmentVariable(name);
    return value.isEmpty() ? fallback : value;
}

} // namespace

QString configPath() { return envOr("CROW_GITHUB_FILE", configDir() + QStringLiteral("/github.toml")); }
QString statePath() { return envOr("CROW_GITHUB_STATE", dataDir() + QStringLiteral("/github-state.json")); }
QString ghProgram() { return envOr("CROW_GH", QStringLiteral("gh")); }

// --- Config -----------------------------------------------------------------

Config Config::defaults()
{
    Config config;
    config.root = expandHome(QStringLiteral("~/GitHub"));
    return config;
}

Config Config::load(const QString &file)
{
    Config config = defaults();
    if (!QFileInfo::exists(file))
        return config;

    toml::table table;
    try {
        table = toml::parse_file(file.toStdString());
    } catch (const toml::parse_error &e) {
        config.error = QStringLiteral("%1, line %2: %3")
                           .arg(file).arg(e.source().begin.line)
                           .arg(QString::fromUtf8(e.description().data(), e.description().size()));
        return config;
    }

    Config read = defaults();
    QString error;
    for (auto &&[k, node] : table) {
        const std::string_view name = k.str();
        const int line = node.source().begin.line;
        auto text = node.value_exact<std::string>();
        QString value = text ? QString::fromStdString(*text).trimmed() : QString();
        if (name == "enabled") {
            if (auto on = node.value_exact<bool>()) {
                read.enabled = *on;
                continue;
            }
            error = QStringLiteral("line %1: \"enabled\" should be true or false").arg(line);
            break;
        }
        if (name != "root" && name != "unsorted" && name != "archive" && name != "index_repo") {
            error = QStringLiteral("line %1: unknown setting \"%2\"").arg(line).arg(QString::fromUtf8(name.data(), name.size()));
            break;
        }
        if (!text || value.isEmpty() || (name != "root" && value.contains(QLatin1Char('/')))) {
            error = QStringLiteral("line %1: \"%2\" should be a name in quotes")
                        .arg(line).arg(QString::fromUtf8(name.data(), name.size()));
            break;
        }
        if (name == "root")
            read.root = expandHome(value);
        else if (name == "unsorted")
            read.unsorted = value;
        else if (name == "archive")
            read.archive = value;
        else
            read.indexRepo = value;
    }
    if (error.isEmpty() && sameName(read.unsorted, read.archive))
        error = QStringLiteral("\"unsorted\" and \"archive\" must be different folders");
    if (!error.isEmpty()) {
        config.error = file + QStringLiteral(", ") + error;
        return config;
    }
    return read;
}

// --- The project list -------------------------------------------------------

const Repo *Account::find(const QString &fullName) const
{
    for (const Repo &repo : repos)
        if (sameName(repo.fullName, fullName))
            return &repo;
    return nullptr;
}

QList<Repo> parseRepoList(const QByteArray &json, QString *error)
{
    QList<Repo> repos;
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(json, &parseError);
    if (!doc.isArray()) {
        if (error)
            *error = QStringLiteral("GitHub's project list couldn't be read (%1)").arg(parseError.errorString());
        return repos;
    }
    for (const QJsonValue &value : doc.array()) {
        const QJsonObject o = value.toObject();
        Repo repo;
        repo.fullName = o.value(QLatin1String("nameWithOwner")).toString();
        repo.name = o.value(QLatin1String("name")).toString();
        repo.owner = o.value(QLatin1String("owner")).toObject().value(QLatin1String("login")).toString();
        repo.description = o.value(QLatin1String("description")).toString();
        repo.url = o.value(QLatin1String("url")).toString();
        repo.isPrivate = o.value(QLatin1String("isPrivate")).toBool();
        repo.archived = o.value(QLatin1String("isArchived")).toBool();
        repo.fork = o.value(QLatin1String("isFork")).toBool();
        for (const QJsonValue &topic : o.value(QLatin1String("repositoryTopics")).toArray())
            repo.topics << topic.toObject().value(QLatin1String("name")).toString();
        if (repo.fullName.isEmpty() || repo.name.isEmpty())
            continue;
        repos << repo;
    }
    return repos;
}

namespace {

bool runGh(const QStringList &args, int timeoutMs, QByteArray *out, QString *error,
           const QByteArray &input = {}, bool *notFound = nullptr)
{
    if (notFound)
        *notFound = false;
    QProcess gh;
    gh.start(ghProgram(), args);
    if (!gh.waitForStarted(5000)) {
        *error = QStringLiteral("the GitHub CLI (gh) isn't installed");
        return false;
    }
    if (!input.isNull())
        gh.write(input);
    gh.closeWriteChannel();
    if (!gh.waitForFinished(timeoutMs)) {
        gh.kill();
        gh.waitForFinished(2000);
        *error = QStringLiteral("GitHub didn't answer in time");
        return false;
    }
    if (gh.exitStatus() != QProcess::NormalExit || gh.exitCode() != 0) {
        const QString said = QString::fromUtf8(gh.readAllStandardError()).trimmed();
        if (notFound)
            *notFound = said.contains(QLatin1String("HTTP 404"));
        *error = said.contains(QLatin1String("auth login"))
                     ? QStringLiteral("not signed in to GitHub (run: gh auth login)")
                     : QStringLiteral("gh failed: %1").arg(said.isEmpty() ? QStringLiteral("no reason given") : said.section(QLatin1Char('\n'), 0, 0));
        return false;
    }
    *out = gh.readAllStandardOutput();
    return true;
}

} // namespace

Account fetchAccount(int timeoutMs)
{
    Account account;
    QByteArray out;
    if (!runGh({ QStringLiteral("api"), QStringLiteral("user"), QStringLiteral("--jq"), QStringLiteral(".login") },
               timeoutMs, &out, &account.error))
        return account;
    account.login = QString::fromUtf8(out).trimmed();
    if (account.login.isEmpty()) {
        account.error = QStringLiteral("GitHub didn't say who is signed in");
        return account;
    }
    if (!runGh({ QStringLiteral("repo"), QStringLiteral("list"), account.login,
                 QStringLiteral("--limit"), QStringLiteral("2000"), QStringLiteral("--json"),
                 QStringLiteral("nameWithOwner,name,owner,description,url,isPrivate,isArchived,isFork,repositoryTopics") },
               timeoutMs, &out, &account.error))
        return account;
    account.repos = parseRepoList(out, &account.error);
    return account;
}

// --- Reading the tree -------------------------------------------------------

QString topicFor(const QString &folderName)
{
    // Letters lose their accents; anything else that isn't a-z or 0-9 is a hyphen.
    const QString plain = folderName.normalized(QString::NormalizationForm_KD).toLower();
    QString topic;
    for (const QChar c : plain) {
        if ((c >= QLatin1Char('a') && c <= QLatin1Char('z')) || (c >= QLatin1Char('0') && c <= QLatin1Char('9')))
            topic += c;
        else if (c.category() == QChar::Mark_NonSpacing)
            continue;
        else if (!topic.isEmpty() && !topic.endsWith(QLatin1Char('-')))
            topic += QLatin1Char('-');
    }
    while (topic.endsWith(QLatin1Char('-')))
        topic.chop(1);
    if (topic.size() > kMaxTopicLength) {
        topic.truncate(kMaxTopicLength);
        while (topic.endsWith(QLatin1Char('-')))
            topic.chop(1);
    }
    return topic;
}

QString repoFromUrl(const QString &url)
{
    static const QRegularExpression re(QStringLiteral(
        R"(^(?:(?:https?|ssh|git)://(?:[^@/]+@)?github\.com(?::\d+)?/|[^@/:]+@github\.com:|github\.com:)([A-Za-z0-9-]+)/([A-Za-z0-9._-]+?)(?:\.git)?/?$)"));
    const auto m = re.match(url.trimmed());
    if (!m.hasMatch())
        return {};
    return m.captured(1) + QLatin1Char('/') + m.captured(2);
}

namespace {

QString gitConfigFile(const QString &cloneDir)
{
    const QString dotGit = cloneDir + QStringLiteral("/.git");
    const QFileInfo info(dotGit);
    if (info.isDir())
        return dotGit + QStringLiteral("/config");
    // A ".git" file ("gitdir: …"): a worktree or a submodule.
    QFile f(dotGit);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    const QString line = QString::fromUtf8(f.readLine(4096)).trimmed();
    if (!line.startsWith(QLatin1String("gitdir:")))
        return {};
    QString gitDir = line.mid(7).trimmed();
    if (QDir::isRelativePath(gitDir))
        gitDir = QDir::cleanPath(cloneDir + QLatin1Char('/') + gitDir);
    QFile common(gitDir + QStringLiteral("/commondir"));
    if (common.open(QIODevice::ReadOnly)) {
        QString c = QString::fromUtf8(common.readAll()).trimmed();
        gitDir = QDir::isRelativePath(c) ? QDir::cleanPath(gitDir + QLatin1Char('/') + c) : c;
    }
    return gitDir + QStringLiteral("/config");
}

} // namespace

QString originUrl(const QString &cloneDir)
{
    QFile f(gitConfigFile(cloneDir));
    if (!f.open(QIODevice::ReadOnly))
        return {};
    static const QRegularExpression section(QStringLiteral(R"(^\[\s*remote\s+"origin"\s*\]$)"));
    bool inOrigin = false;
    while (!f.atEnd()) {
        const QString line = QString::fromUtf8(f.readLine(65536)).trimmed();
        if (line.startsWith(QLatin1Char('['))) {
            inOrigin = section.match(line).hasMatch();
            continue;
        }
        if (!inOrigin)
            continue;
        const int eq = line.indexOf(QLatin1Char('='));
        if (eq > 0 && line.left(eq).trimmed().compare(QLatin1String("url"), Qt::CaseInsensitive) == 0)
            return line.mid(eq + 1).trimmed();
    }
    return {};
}

QString readStandIn(const QString &dir, QString *error)
{
    const QString file = dir + QLatin1Char('/') + QLatin1String(kStandInFile);
    try {
        const toml::table table = toml::parse_file(file.toStdString());
        if (auto repo = table["repo"].value_exact<std::string>()) {
            const QString name = QString::fromStdString(*repo).trimmed();
            static const QRegularExpression valid(QStringLiteral(R"(^[A-Za-z0-9-]+/[A-Za-z0-9._-]+$)"));
            if (valid.match(name).hasMatch())
                return name;
        }
        if (error)
            *error = QStringLiteral("%1: no project named in it").arg(file);
    } catch (const toml::parse_error &e) {
        if (error)
            *error = QStringLiteral("%1, line %2: %3").arg(file).arg(e.source().begin.line)
                         .arg(QString::fromUtf8(e.description().data(), e.description().size()));
    }
    return {};
}

Tree scan(const Config &config)
{
    Tree tree;
    const QDir root(config.root);
    tree.rootExists = root.exists();
    if (!tree.rootExists)
        return tree;

    std::function<void(const QString &, const QStringList &)> walk = [&](const QString &dir, const QStringList &groups) {
        const QFileInfoList children = QDir(dir).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::IgnoreCase);
        for (const QFileInfo &child : children) {
            const QString path = child.absoluteFilePath();
            const QString relative = root.relativeFilePath(path);
            if (child.isSymLink()) {
                tree.problems << QStringLiteral("%1 is a shortcut to another folder: skipped").arg(relative);
                continue;
            }
            const bool isStandIn = QFileInfo::exists(path + QLatin1Char('/') + QLatin1String(kStandInFile));
            const bool isClone = QFileInfo::exists(path + QStringLiteral("/.git"));
            if (isStandIn && isClone) {
                tree.problems << QStringLiteral("%1 is both a downloaded project and a stand-in: skipped").arg(relative);
                continue;
            }
            if (isStandIn || isClone) {
                Placed placed;
                placed.path = path;
                placed.kind = isClone ? FolderKind::Clone : FolderKind::StandIn;
                placed.groups = groups;
                if (isClone) {
                    placed.repo = repoFromUrl(originUrl(path));
                    // A stand-in dropped into a project folder by mistake.
                    const QFileInfoList inside = QDir(path).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
                    for (const QFileInfo &in : inside)
                        if (QFileInfo::exists(in.absoluteFilePath() + QLatin1Char('/') + QLatin1String(kStandInFile)))
                            tree.problems << QStringLiteral("%1 is inside the project %2: move it out")
                                                 .arg(root.relativeFilePath(in.absoluteFilePath()), relative);
                } else {
                    QString error;
                    placed.repo = readStandIn(path, &error);
                    if (placed.repo.isEmpty()) {
                        tree.problems << error;
                        continue;
                    }
                }
                tree.projects << placed;
                continue;
            }
            if (child.fileName().startsWith(QLatin1Char('.')))
                continue;
            if (groups.size() + 1 >= kMaxDepth) {
                tree.problems << QStringLiteral("%1 is nested too deep: skipped").arg(relative);
                continue;
            }
            tree.groups << relative;
            walk(path, groups + QStringList { child.fileName() });
        }
    };
    walk(root.absolutePath(), {});
    return tree;
}

// --- State ------------------------------------------------------------------

State State::load(const QString &file)
{
    State state;
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly))
        return state;
    const QJsonObject added = QJsonDocument::fromJson(f.readAll()).object().value(QLatin1String("added")).toObject();
    for (auto it = added.begin(); it != added.end(); ++it) {
        QStringList topics;
        for (const QJsonValue &v : it.value().toArray())
            topics << v.toString();
        state.added.insert(key(it.key()), topics);
    }
    return state;
}

bool State::save(const QString &file, QString *error) const
{
    QJsonObject added;
    for (auto it = this->added.begin(); it != this->added.end(); ++it)
        if (!it.value().isEmpty())
            added.insert(it.key(), QJsonArray::fromStringList(it.value()));
    QDir().mkpath(QFileInfo(file).absolutePath());
    QSaveFile f(file);
    if (!f.open(QIODevice::WriteOnly)) {
        if (error)
            *error = f.errorString();
        return false;
    }
    f.write(QJsonDocument(QJsonObject { { QStringLiteral("added"), added } }).toJson());
    if (!f.commit()) {
        if (error)
            *error = f.errorString();
        return false;
    }
    return true;
}

// --- The plan ---------------------------------------------------------------

namespace {

// In a folder with the archive name, at any level ("Linux/Archived").
bool inArchive(const Config &config, const QStringList &groups)
{
    for (const QString &g : groups)
        if (sameName(g, config.archive))
            return true;
    return false;
}

// The topics a project's folders give, or nullopt (with a problem) if one gives none.
std::optional<QStringList> folderTopics(const Config &config, const Placed &placed, const QDir &root,
                                        QStringList *problems)
{
    QStringList topics;
    for (int i = 0; i < placed.groups.size(); ++i) {
        const QString &group = placed.groups.at(i);
        if ((i == 0 && sameName(group, config.unsorted)) || sameName(group, config.archive))
            continue;
        const QString topic = topicFor(group);
        if (topic.isEmpty()) {
            *problems << QStringLiteral("the folder \"%1\" (above %2) gives no GitHub topic: use some letters or numbers in its name")
                             .arg(group, root.relativeFilePath(placed.path));
            return std::nullopt;
        }
        if (!topics.contains(topic))
            topics << topic;
    }
    return topics;
}

} // namespace

Plan makePlan(const Config &config, const Tree &tree, const Account &account, const State &state)
{
    Plan plan;
    plan.problems = tree.problems;
    const QDir root(config.root);

    QMap<QString, QList<const Placed *>> byRepo;
    for (const Placed &placed : tree.projects) {
        if (placed.repo.isEmpty()) {
            plan.notYours << QStringLiteral("%1 (not from GitHub)").arg(root.relativeFilePath(placed.path));
            continue;
        }
        const QString owner = placed.repo.section(QLatin1Char('/'), 0, 0);
        if (!sameName(owner, account.login)) {
            plan.notYours << QStringLiteral("%1 (%2)").arg(root.relativeFilePath(placed.path), placed.repo);
            continue;
        }
        if (!account.find(placed.repo)) {
            plan.problems << QStringLiteral("%1: %2 isn't on GitHub (deleted or renamed there?)")
                                 .arg(root.relativeFilePath(placed.path), placed.repo);
            continue;
        }
        byRepo[key(placed.repo)] << &placed;
    }

    for (const Repo &repo : account.repos) {
        if (sameName(repo.name, config.indexRepo))
            continue;   // the index page's own project is the helper's, not filed
        const QList<const Placed *> places = byRepo.value(key(repo.fullName));
        if (places.isEmpty()) {
            plan.missing << repo.fullName;
            continue;
        }
        if (places.size() > 1) {
            QStringList where;
            for (const Placed *p : places)
                where << root.relativeFilePath(p->path);
            plan.problems << QStringLiteral("%1 is in more than one place: %2").arg(repo.name, where.join(QStringLiteral(", ")));
            continue;
        }
        const Placed &placed = *places.first();
        Change change;
        change.repo = repo.fullName;
        change.path = placed.path;
        change.topics = repo.topics;

        if (inArchive(config, placed.groups)) {
            // Archived projects are read-only on GitHub: their topics stay as they were.
            if (!repo.archived)
                change.archived = true;
        } else {
            const auto wanted = folderTopics(config, placed, root, &plan.problems);
            if (!wanted)
                continue;
            QStringList managed;
            for (const QString &t : state.added.value(key(repo.fullName)))
                if (repo.topics.contains(t))
                    managed << t;
            QStringList topics;
            for (const QString &t : repo.topics)
                if (!managed.contains(t) || wanted->contains(t))
                    topics << t;
                else
                    change.removeTopics << t;
            for (const QString &t : *wanted)
                if (!topics.contains(t)) {
                    topics << t;
                    change.addTopics << t;
                }
            if (topics.size() > kMaxTopics) {
                plan.problems << QStringLiteral("%1 would have %2 topics; GitHub allows %3")
                                     .arg(repo.name).arg(topics.size()).arg(kMaxTopics);
                continue;
            }
            change.topics = topics;
            if (repo.archived)
                change.archived = false;
        }
        if (!change.addTopics.isEmpty() || !change.removeTopics.isEmpty() || change.archived)
            plan.changes << change;
    }
    return plan;
}

// --- Stand-ins --------------------------------------------------------------

FillResult fill(const Config &config, const Plan &plan, const Account &account)
{
    FillResult result;
    // Both special folders exist from the start, so there is somewhere to drag to.
    if (!QDir().mkpath(config.root + QLatin1Char('/') + config.unsorted))
        result.problems << QStringLiteral("couldn't make %1").arg(config.unsorted);
    for (const QString &fullName : plan.missing) {
        const Repo *repo = account.find(fullName);
        if (!repo)
            continue;
        const QString dir = QStringLiteral("%1/%2/%3").arg(config.root, repo->archived ? config.archive : config.unsorted, repo->name);
        if (QFileInfo::exists(dir)) {
            result.problems << QStringLiteral("%1 already exists, so no stand-in was made for %2")
                                   .arg(QDir(config.root).relativeFilePath(dir), repo->fullName);
            continue;
        }
        if (!QDir().mkpath(dir)) {
            result.problems << QStringLiteral("couldn't make %1").arg(dir);
            continue;
        }
        QSaveFile f(dir + QLatin1Char('/') + QLatin1String(kStandInFile));
        if (!f.open(QIODevice::WriteOnly)) {
            result.problems << QStringLiteral("couldn't write in %1").arg(dir);
            continue;
        }
        f.write(QStringLiteral("# Crow Files: a stand-in for a GitHub project that isn't downloaded here.\n"
                               "# File this folder anywhere under %1; don't edit this file.\n"
                               "repo = \"%2\"\n").arg(QDir(config.root).dirName(), repo->fullName).toUtf8());
        if (!f.commit()) {
            result.problems << QStringLiteral("couldn't write in %1").arg(dir);
            continue;
        }
        result.created << dir;
    }
    return result;
}

// --- The index page ---------------------------------------------------------

namespace {

QString escapeMarkdown(QString text)
{
    static const QString special = QStringLiteral("\\`*_[]<>#|");
    QString out;
    for (const QChar c : text.replace(QLatin1Char('\n'), QLatin1Char(' ')))
        out += special.contains(c) ? QStringLiteral("\\") + c : QString(c);
    return out;
}

struct Group
{
    QMap<QString, Group> children;          // ordered by lowercased name
    QMap<QString, QString> childNames;      // lowercased → as written
    QList<const Repo *> repos;

    int count() const
    {
        int n = repos.size();
        for (const Group &g : children)
            n += g.count();
        return n;
    }
};

} // namespace

QString indexMarkdown(const Config &config, const Tree &tree, const Account &account)
{
    Group top;
    for (const Placed &placed : tree.projects) {
        const Repo *repo = placed.repo.isEmpty() ? nullptr : account.find(placed.repo);
        if (!repo || !sameName(repo->owner, account.login))
            continue;
        Group *g = &top;
        for (const QString &name : placed.groups) {
            g->childNames.insert(name.toLower(), name);
            g = &g->children[name.toLower()];
        }
        if (!g->repos.contains(repo))
            g->repos << repo;
    }

    const QString base = QStringLiteral("https://github.com/%1?tab=repositories").arg(account.login);
    QString md;
    md += QStringLiteral("# My GitHub projects\n\n");
    md += QStringLiteral("The folders in `~/%1` on my computer, kept up to date by "
                         "[Crow Files](https://github.com/RobbieUK1/crow-files). "
                         "Move a project there, not here: this page is rewritten.\n")
              .arg(QDir(config.root).dirName());

    std::function<void(const Group &, const QStringList &)> write = [&](const Group &g, const QStringList &path) {
        QList<const Repo *> repos = g.repos;
        std::sort(repos.begin(), repos.end(), [](const Repo *a, const Repo *b) {
            return a->name.compare(b->name, Qt::CaseInsensitive) < 0;
        });
        if (!repos.isEmpty() || path.isEmpty()) {
            for (const Repo *repo : repos) {
                QStringList marks;
                marks << (repo->isPrivate ? QStringLiteral("private") : QStringLiteral("public"));
                if (repo->archived)
                    marks << QStringLiteral("archived");
                if (repo->fork)
                    marks << QStringLiteral("fork");
                md += QStringLiteral("- [%1](%2)").arg(escapeMarkdown(repo->name), repo->url);
                if (!repo->description.trimmed().isEmpty())
                    md += QStringLiteral(" — ") + escapeMarkdown(repo->description.trimmed());
                md += QStringLiteral(" · *%1*\n").arg(marks.join(QStringLiteral(", ")));
            }
        }
        for (auto it = g.children.begin(); it != g.children.end(); ++it) {
            if (it.value().count() == 0)
                continue;
            const QString name = g.childNames.value(it.key());
            const QStringList childPath = path + QStringList { name };
            const int level = std::min<int>(childPath.size() + 1, 6);
            if (!md.endsWith(QLatin1String("\n\n")))
                md += QLatin1Char('\n');
            md += QString(level, QLatin1Char('#')) + QLatin1Char(' ')
                  + escapeMarkdown(childPath.join(QStringLiteral(" › ")));
            const bool special = (path.isEmpty() && sameName(name, config.unsorted)) || sameName(name, config.archive);
            const QString topic = special ? QString() : topicFor(name);
            if (!topic.isEmpty())
                md += QStringLiteral(" · [on GitHub](%1&q=topic%3A%2)").arg(base, topic);
            md += QStringLiteral("\n\n");
            write(it.value(), childPath);
        }
    };
    if (!top.repos.isEmpty())
        md += QStringLiteral("\n## Not in a folder\n\n");
    write(top, {});
    return md;
}

// --- Writing to GitHub ------------------------------------------------------

namespace {

constexpr int kWriteTimeoutMs = 30000;

bool ghApi(const QString &method, const QString &endpoint, const QJsonObject &body,
           QByteArray *out, QString *error, bool *notFound = nullptr)
{
    QStringList args { QStringLiteral("api"), QStringLiteral("-X"), method, endpoint };
    QByteArray input;
    if (!body.isEmpty()) {
        args << QStringLiteral("--input") << QStringLiteral("-");
        input = QJsonDocument(body).toJson(QJsonDocument::Compact);
    }
    return runGh(args, kWriteTimeoutMs, out, error, input, notFound);
}

} // namespace

QString describe(const Change &change)
{
    QStringList what;
    if (change.archived && !*change.archived)
        what << QStringLiteral("un-archive");
    if (!change.addTopics.isEmpty())
        what << QStringLiteral("add topics %1").arg(change.addTopics.join(QStringLiteral(", ")));
    if (!change.removeTopics.isEmpty())
        what << QStringLiteral("remove topics %1").arg(change.removeTopics.join(QStringLiteral(", ")));
    if (change.archived && *change.archived)
        what << QStringLiteral("archive");
    return what.join(QStringLiteral("; "));
}

ApplyResult apply(const Plan &plan, State &state, const QString &stateFile, const QString &only)
{
    ApplyResult result;
    for (const Change &change : plan.changes) {
        const QString name = change.repo.section(QLatin1Char('/'), 1);
        if (!only.isEmpty() && !sameName(name, only) && !sameName(change.repo, only))
            continue;
        const QString endpoint = QStringLiteral("repos/") + change.repo;
        QByteArray out;
        QString error;

        if (change.archived && !*change.archived
            && !ghApi(QStringLiteral("PATCH"), endpoint, { { QStringLiteral("archived"), false } }, &out, &error)) {
            result.failed << QStringLiteral("%1: couldn't un-archive (%2)").arg(name, error);
            continue;
        }
        if (!change.addTopics.isEmpty() || !change.removeTopics.isEmpty()) {
            if (!ghApi(QStringLiteral("PUT"), endpoint + QStringLiteral("/topics"),
                       { { QStringLiteral("names"), QJsonArray::fromStringList(change.topics) } }, &out, &error)) {
                result.failed << QStringLiteral("%1: couldn't change topics (%2)").arg(name, error);
                continue;
            }
            QStringList added = state.added.value(key(change.repo));
            for (const QString &t : change.removeTopics)
                added.removeAll(t);
            for (const QString &t : change.addTopics)
                if (!added.contains(t))
                    added << t;
            state.added.insert(key(change.repo), added);
            QString saveError;
            if (!state.save(stateFile, &saveError))
                result.failed << QStringLiteral("couldn't save %1 (%2)").arg(stateFile, saveError);
        }
        if (change.archived && *change.archived
            && !ghApi(QStringLiteral("PATCH"), endpoint, { { QStringLiteral("archived"), true } }, &out, &error)) {
            result.failed << QStringLiteral("%1: couldn't archive (%2)").arg(name, error);
            continue;
        }
        result.done << QStringLiteral("%1: %2").arg(name, describe(change));
    }
    return result;
}

IndexOutcome updateIndex(const Config &config, const Account &account, const QString &markdown, QString *error)
{
    const QString repo = account.login + QLatin1Char('/') + config.indexRepo;
    QByteArray out;
    bool notFound = false;
    bool created = false;
    if (ghApi(QStringLiteral("GET"), QStringLiteral("repos/") + repo, {}, &out, error, &notFound)) {
        if (!QJsonDocument::fromJson(out).object().value(QLatin1String("private")).toBool()) {
            *error = QStringLiteral("%1 isn't private, so the index (which lists private projects) wasn't written to it").arg(repo);
            return IndexOutcome::Failed;
        }
    } else if (notFound) {
        const QJsonObject body {
            { QStringLiteral("name"), config.indexRepo },
            { QStringLiteral("private"), true },
            { QStringLiteral("description"), QStringLiteral("My GitHub projects, filed in folders. Kept up to date by Crow Files.") },
            { QStringLiteral("has_issues"), false },
            { QStringLiteral("has_projects"), false },
            { QStringLiteral("has_wiki"), false },
        };
        if (!ghApi(QStringLiteral("POST"), QStringLiteral("user/repos"), body, &out, error))
            return IndexOutcome::Failed;
        created = true;
    } else {
        return IndexOutcome::Failed;
    }

    const QString readme = QStringLiteral("repos/%1/contents/README.md").arg(repo);
    QString sha;
    if (!created) {
        QString readError;
        if (ghApi(QStringLiteral("GET"), readme, {}, &out, &readError, &notFound)) {
            const QJsonObject file = QJsonDocument::fromJson(out).object();
            sha = file.value(QLatin1String("sha")).toString();
            const QByteArray current = QByteArray::fromBase64(
                file.value(QLatin1String("content")).toString().remove(QLatin1Char('\n')).toLatin1());
            if (current == markdown.toUtf8())
                return IndexOutcome::Unchanged;
        } else if (!notFound) {   // not found: an empty project, or no README yet
            *error = readError;
            return IndexOutcome::Failed;
        }
    }
    QJsonObject body {
        { QStringLiteral("message"), QStringLiteral("Update the index from the folders") },
        { QStringLiteral("content"), QString::fromLatin1(markdown.toUtf8().toBase64()) },
    };
    if (!sha.isEmpty())
        body.insert(QStringLiteral("sha"), sha);
    if (!ghApi(QStringLiteral("PUT"), readme, body, &out, error))
        return IndexOutcome::Failed;
    return created ? IndexOutcome::Created : IndexOutcome::Updated;
}

// --- Downloads --------------------------------------------------------------

namespace {

// git, kept inside one project folder: if the folder isn't a working git
// project, git must say so, never climb to a project above it (a folder
// whose .git is broken would otherwise act on whatever contains it).
void confineGit(QProcess &p, const QString &dir)
{
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("GIT_CEILING_DIRECTORIES"), QFileInfo(QDir::cleanPath(dir)).absolutePath());
    p.setProcessEnvironment(env);
}

bool runQuiet(const QString &program, const QStringList &args, const QString &workDir, int timeoutMs,
              QByteArray *out, QString *error)
{
    QProcess p;
    p.setWorkingDirectory(workDir);
    if (program == QLatin1String("git"))
        confineGit(p, workDir);
    p.start(program, args);
    if (!p.waitForStarted(5000)) {
        *error = QStringLiteral("%1 isn't installed").arg(program);
        return false;
    }
    p.closeWriteChannel();
    if (!p.waitForFinished(timeoutMs)) {
        p.kill();
        p.waitForFinished(2000);
        *error = QStringLiteral("%1 took too long").arg(program);
        return false;
    }
    if (out)
        *out = p.readAllStandardOutput();
    if (p.exitStatus() != QProcess::NormalExit || p.exitCode() != 0) {
        const QString said = QString::fromUtf8(p.readAllStandardError()).trimmed().section(QLatin1Char('\n'), -1);
        *error = said.isEmpty() ? QStringLiteral("%1 failed").arg(program) : said;
        return false;
    }
    return true;
}

bool isStandIn(const QString &dir) { return QFileInfo::exists(dir + QLatin1Char('/') + QLatin1String(kStandInFile)); }

bool writeStandIn(const QString &dir, const QString &repo)
{
    QSaveFile f(dir + QLatin1Char('/') + QLatin1String(kStandInFile));
    if (!f.open(QIODevice::WriteOnly))
        return false;
    f.write(QStringLiteral("# Crow Files: a stand-in for a GitHub project that isn't downloaded here.\n"
                           "# File this folder anywhere; don't edit this file.\n"
                           "repo = \"%1\"\n").arg(repo).toUtf8());
    return f.commit();
}

} // namespace

QStringList standInsUnder(const QString &path)
{
    const QString clean = QDir::cleanPath(path);
    if (isStandIn(clean))
        return { clean };
    if (QFileInfo::exists(clean + QStringLiteral("/.git")))
        return {};
    QStringList found;
    std::function<void(const QString &, int)> walk = [&](const QString &dir, int depth) {
        if (depth > kMaxDepth)
            return;
        const QFileInfoList children = QDir(dir).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::IgnoreCase);
        for (const QFileInfo &child : children) {
            if (child.isSymLink() || child.fileName().startsWith(QLatin1Char('.')))
                continue;
            const QString p = child.absoluteFilePath();
            if (isStandIn(p))
                found << p;
            else if (!QFileInfo::exists(p + QStringLiteral("/.git")))
                walk(p, depth + 1);
        }
    };
    walk(clean, 0);
    return found;
}

bool download(const QString &standIn, QString *error, int timeoutMs)
{
    const QString dir = QDir::cleanPath(standIn);
    const QString repo = readStandIn(dir, error);
    if (repo.isEmpty())
        return false;
    if (QDir(dir).entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot)
        != QStringList { QLatin1String(kStandInFile) }) {
        *error = QStringLiteral("%1 has other things in it, so it was left alone").arg(QFileInfo(dir).fileName());
        return false;
    }
    const QFileInfo info(dir);
    const QString parent = info.absolutePath();
    const QString temp = parent + QStringLiteral("/.") + info.fileName() + QStringLiteral(".crow-download");
    if (QFileInfo::exists(temp))
        QDir(temp).removeRecursively();   // an earlier attempt that didn't finish

    QByteArray out;
    if (!runQuiet(ghProgram(), { QStringLiteral("repo"), QStringLiteral("clone"), repo, temp, QStringLiteral("--"), QStringLiteral("--quiet") },
                  parent, timeoutMs, &out, error)) {
        QDir(temp).removeRecursively();
        return false;
    }
    if (!QFileInfo::exists(temp + QStringLiteral("/.git"))) {
        QDir(temp).removeRecursively();
        *error = QStringLiteral("the download didn't arrive");
        return false;
    }
    // The stand-in steps aside only now; if the swap fails it comes back.
    const QString aside = parent + QStringLiteral("/.") + info.fileName() + QStringLiteral(".crow-standin");
    QDir(aside).removeRecursively();
    if (!QDir().rename(dir, aside)) {
        QDir(temp).removeRecursively();
        *error = QStringLiteral("couldn't move the stand-in aside");
        return false;
    }
    if (!QDir().rename(temp, dir)) {
        QDir().rename(aside, dir);
        QDir(temp).removeRecursively();
        *error = QStringLiteral("couldn't put the download in place");
        return false;
    }
    QDir(aside).removeRecursively();
    return true;
}

bool removeDownload(const QString &clone, QString *error)
{
    const QString dir = QDir::cleanPath(clone);
    const QString repo = repoFromUrl(originUrl(dir));
    if (repo.isEmpty()) {
        *error = QStringLiteral("%1 isn't a downloaded GitHub project").arg(QFileInfo(dir).fileName());
        return false;
    }
    QByteArray out;
    // Brings the view of GitHub up to date, so "not pushed" is measured against what's really there.
    if (!runQuiet(QStringLiteral("git"), { QStringLiteral("fetch"), QStringLiteral("--quiet"), QStringLiteral("origin") },
                  dir, 120000, nullptr, error)) {
        *error = QStringLiteral("couldn't check with GitHub (%1)").arg(*error);
        return false;
    }
    if (!runQuiet(QStringLiteral("git"), { QStringLiteral("status"), QStringLiteral("--porcelain") }, dir, 60000, &out, error))
        return false;
    if (!out.trimmed().isEmpty()) {
        *error = QStringLiteral("%1 has changes that aren't on GitHub yet").arg(QFileInfo(dir).fileName());
        return false;
    }
    if (!runQuiet(QStringLiteral("git"), { QStringLiteral("log"), QStringLiteral("--branches"), QStringLiteral("--not"),
                                           QStringLiteral("--remotes"), QStringLiteral("--oneline") }, dir, 60000, &out, error))
        return false;
    if (!out.trimmed().isEmpty()) {
        *error = QStringLiteral("%1 has saved versions (commits) that aren't on GitHub yet").arg(QFileInfo(dir).fileName());
        return false;
    }
    if (!runQuiet(QStringLiteral("git"), { QStringLiteral("stash"), QStringLiteral("list") }, dir, 60000, &out, error))
        return false;
    if (!out.trimmed().isEmpty()) {
        *error = QStringLiteral("%1 has set-aside changes (stashes)").arg(QFileInfo(dir).fileName());
        return false;
    }

    // Everything is on GitHub. The copy goes to the trash under its own name
    // (restoring it puts it back here), then the stand-in takes its place.
    QFile copy(dir);
    if (!copy.moveToTrash()) {
        *error = QStringLiteral("%1 couldn't go to the trash (%2), so it was kept").arg(QFileInfo(dir).fileName(), copy.errorString());
        return false;
    }
    if (!QDir().mkpath(dir) || !writeStandIn(dir, repo)) {
        *error = QStringLiteral("the copy is in the trash, but the stand-in couldn't be made (run: crow-github fill)");
        return false;
    }
    return true;
}

bool moveIn(const Config &config, const QString &copy, QString *target, QString *error)
{
    const QString from = QDir::cleanPath(QFileInfo(copy).absoluteFilePath());
    const QString root = QDir::cleanPath(config.root);
    const QString name = QFileInfo(from).fileName();
    if (!QFileInfo(from + QStringLiteral("/.git")).exists()) {
        *error = QStringLiteral("%1 isn't a downloaded project").arg(name);
        return false;
    }
    if (from == root || from.startsWith(root + QLatin1Char('/')) || root.startsWith(from + QLatin1Char('/'))) {
        *error = QStringLiteral("%1 is already in %2").arg(name, QDir(root).dirName());
        return false;
    }
    const QString repo = repoFromUrl(originUrl(from));
    if (repo.isEmpty()) {
        *error = QStringLiteral("%1 doesn't come from GitHub").arg(name);
        return false;
    }
    const Tree tree = scan(config);
    QString standIn;
    for (const Placed &p : tree.projects) {
        if (!sameName(p.repo, repo))
            continue;
        if (p.kind == FolderKind::Clone) {
            *error = QStringLiteral("%1 already has a downloaded copy in %2: %3")
                         .arg(repo, QDir(root).dirName(), QDir(root).relativeFilePath(p.path));
            return false;
        }
        standIn = p.path;
    }
    if (standIn.isEmpty()) {
        *error = QStringLiteral("%1 has no stand-in in %2 (run: crow-github fill)").arg(repo, QDir(root).dirName());
        return false;
    }
    if (QDir(standIn).entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot)
        != QStringList { QLatin1String(kStandInFile) }) {
        *error = QStringLiteral("the stand-in %1 has other things in it, so it was left alone").arg(QDir(root).relativeFilePath(standIn));
        return false;
    }
    // A rename only: never a copy-and-delete of someone's work.
    if (QStorageInfo(from).device() != QStorageInfo(standIn).device()) {
        *error = QStringLiteral("%1 is on a different disk from %2; moving it would mean copying it").arg(name, QDir(root).dirName());
        return false;
    }
    const QFileInfo place(standIn);
    const QString aside = place.absolutePath() + QStringLiteral("/.") + place.fileName() + QStringLiteral(".crow-standin");
    QDir(aside).removeRecursively();
    if (!QDir().rename(standIn, aside)) {
        *error = QStringLiteral("couldn't move the stand-in aside");
        return false;
    }
    if (!QDir().rename(from, standIn)) {
        QDir().rename(aside, standIn);
        *error = QStringLiteral("couldn't move %1 (nothing was changed)").arg(name);
        return false;
    }
    QDir(aside).removeRecursively();
    *target = standIn;
    return true;
}

QString projectUrl(const QString &dir)
{
    QString repo = isStandIn(dir) ? readStandIn(dir) : repoFromUrl(originUrl(dir));
    return repo.isEmpty() ? QString() : QStringLiteral("https://github.com/") + repo;
}

bool setEnabled(const QString &file, bool enabled, QString *error)
{
    QString text;
    QFile in(file);
    if (in.exists()) {
        if (!in.open(QIODevice::ReadOnly)) {
            *error = in.errorString();
            return false;
        }
        text = QString::fromUtf8(in.readAll());
        in.close();
    }
    static const QRegularExpression line(QStringLiteral(R"(^[ \t]*enabled[ \t]*=.*$)"), QRegularExpression::MultilineOption);
    const QString wanted = QStringLiteral("enabled = %1").arg(enabled ? QStringLiteral("true") : QStringLiteral("false"));
    if (line.match(text).hasMatch()) {
        text.replace(line, wanted);
    } else {
        if (text.isEmpty())
            text = QStringLiteral("# Crow Files: GitHub projects (Preferences → Crow Files → GitHub Projects).\n"
                                  "# root = \"~/GitHub\"\n# unsorted = \"Unsorted\"\n# archive = \"Archived\"\n"
                                  "# index_repo = \"GitHub-Index\"\n");
        if (!text.endsWith(QLatin1Char('\n')))
            text += QLatin1Char('\n');
        // Before any [table], so it stays a top-level setting.
        static const QRegularExpression table(QStringLiteral(R"(^\[)"), QRegularExpression::MultilineOption);
        const auto m = table.match(text);
        if (m.hasMatch())
            text.insert(m.capturedStart(), wanted + QLatin1Char('\n'));
        else
            text += wanted + QLatin1Char('\n');
    }
    // Checked before it's written.
    try {
        (void)toml::parse(text.toStdString());
    } catch (const toml::parse_error &e) {
        *error = QStringLiteral("%1 has a mistake; fix it first (%2)").arg(file,
                     QString::fromUtf8(e.description().data(), e.description().size()));
        return false;
    }
    QDir().mkpath(QFileInfo(file).absolutePath());
    QSaveFile out(file);
    if (!out.open(QIODevice::WriteOnly)) {
        *error = out.errorString();
        return false;
    }
    out.write(text.toUtf8());
    if (!out.commit()) {
        *error = out.errorString();
        return false;
    }
    return true;
}

// --- Status for the sidebar -------------------------------------------------

QString SyncStatus::path()
{
    return QFileInfo(statePath()).absolutePath() + QStringLiteral("/github-status.json");
}

SyncStatus SyncStatus::load(const QString &file)
{
    SyncStatus status;
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly))
        return status;
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    status.when = QDateTime::fromString(o.value(QLatin1String("when")).toString(), Qt::ISODate);
    status.reached = o.value(QLatin1String("reached")).toBool();
    status.problem = o.value(QLatin1String("problem")).toString();
    status.needsLook = o.value(QLatin1String("needsLook")).toInt();
    return status;
}

bool SyncStatus::save(const QString &file) const
{
    QDir().mkpath(QFileInfo(file).absolutePath());
    QSaveFile f(file);
    if (!f.open(QIODevice::WriteOnly))
        return false;
    f.write(QJsonDocument(QJsonObject {
        { QStringLiteral("when"), when.toString(Qt::ISODate) },
        { QStringLiteral("reached"), reached },
        { QStringLiteral("problem"), problem },
        { QStringLiteral("needsLook"), needsLook },
    }).toJson());
    return f.commit();
}

// --- Visibility, and what the menus know ------------------------------------

QString projectsCachePath()
{
    return QFileInfo(statePath()).absolutePath() + QStringLiteral("/github-projects.json");
}

QHash<QString, ProjectInfo> loadProjectsCache(const QString &file)
{
    QHash<QString, ProjectInfo> out;
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly))
        return out;
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    for (auto it = o.begin(); it != o.end(); ++it) {
        const QJsonObject p = it.value().toObject();
        ProjectInfo info;
        info.repo = p.value(QLatin1String("repo")).toString();
        info.url = p.value(QLatin1String("url")).toString();
        info.isPrivate = p.value(QLatin1String("private")).toBool();
        info.archived = p.value(QLatin1String("archived")).toBool();
        out.insert(it.key(), info);
    }
    return out;
}

bool saveProjectsCache(const QString &file, const QHash<QString, ProjectInfo> &projects)
{
    QJsonObject o;
    for (auto it = projects.begin(); it != projects.end(); ++it)
        o.insert(it.key(), QJsonObject {
            { QStringLiteral("repo"), it->repo },
            { QStringLiteral("url"), it->url },
            { QStringLiteral("private"), it->isPrivate },
            { QStringLiteral("archived"), it->archived },
        });
    QDir().mkpath(QFileInfo(file).absolutePath());
    QSaveFile f(file);
    if (!f.open(QIODevice::WriteOnly))
        return false;
    f.write(QJsonDocument(o).toJson(QJsonDocument::Compact));
    return f.commit();
}

QHash<QString, ProjectInfo> projectsFrom(const Tree &tree, const Account &account)
{
    QHash<QString, ProjectInfo> out;
    for (const Placed &p : tree.projects) {
        const Repo *repo = p.repo.isEmpty() ? nullptr : account.find(p.repo);
        if (!repo)
            continue;
        out.insert(QDir::cleanPath(p.path), ProjectInfo { repo->fullName, repo->url, repo->isPrivate, repo->archived });
    }
    return out;
}

bool setVisibility(const QString &repo, bool makePublic, QString *error)
{
    QByteArray out;
    if (!ghApi(QStringLiteral("GET"), QStringLiteral("repos/") + repo, {}, &out, error))
        return false;
    const QJsonObject current = QJsonDocument::fromJson(out).object();
    if (current.value(QLatin1String("archived")).toBool()) {
        *error = QStringLiteral("%1 is archived, and GitHub keeps archived projects as they are: move it out of Archived first")
                     .arg(repo.section(QLatin1Char('/'), 1));
        return false;
    }
    if (current.value(QLatin1String("private")).toBool() == !makePublic)
        return true;   // already so
    return ghApi(QStringLiteral("PATCH"), QStringLiteral("repos/") + repo,
                 { { QStringLiteral("visibility"), makePublic ? QStringLiteral("public") : QStringLiteral("private") } },
                 &out, error);
}

// --- Renaming ----------------------------------------------------------------

bool isValidProjectName(const QString &name)
{
    static const QRegularExpression re(QStringLiteral("^[A-Za-z0-9._-]{1,100}$"));
    return re.match(name).hasMatch() && name != QLatin1String(".") && name != QLatin1String("..")
           && !name.endsWith(QLatin1String(".git"), Qt::CaseInsensitive);
}

bool renameProject(const QString &dirIn, const QString &newName, RenameResult *result, QString *error)
{
    const QString dir = QDir::cleanPath(QFileInfo(dirIn).absoluteFilePath());
    const QString url = projectUrl(dir);
    if (url.isEmpty()) {
        *error = QStringLiteral("%1 isn't a GitHub project folder").arg(QFileInfo(dir).fileName());
        return false;
    }
    const QString oldRepo = url.mid(QStringLiteral("https://github.com/").size());
    const QString owner = oldRepo.section(QLatin1Char('/'), 0, 0);
    const QString oldName = oldRepo.section(QLatin1Char('/'), 1);
    if (!isValidProjectName(newName)) {
        *error = QStringLiteral("“%1” can't be a GitHub project name: use letters, numbers, - _ and . only (no spaces)").arg(newName);
        return false;
    }
    if (newName == oldName) {
        *error = QStringLiteral("it's already called %1").arg(oldName);
        return false;
    }

    QByteArray out;
    if (!ghApi(QStringLiteral("GET"), QStringLiteral("repos/") + oldRepo, {}, &out, error))
        return false;
    if (QJsonDocument::fromJson(out).object().value(QLatin1String("archived")).toBool()) {
        *error = QStringLiteral("%1 is archived, and GitHub keeps archived projects as they are: move it out of Archived first").arg(oldName);
        return false;
    }
    QString patchError;
    if (!ghApi(QStringLiteral("PATCH"), QStringLiteral("repos/") + oldRepo, { { QStringLiteral("name"), newName } }, &out, &patchError)) {
        *error = patchError.contains(QLatin1String("422"))
                     ? QStringLiteral("GitHub already has a project called %1 (or won't take that name)").arg(newName)
                     : patchError;
        return false;
    }
    QString newRepo = QJsonDocument::fromJson(out).object().value(QLatin1String("full_name")).toString();
    if (newRepo.isEmpty())
        newRepo = owner + QLatin1Char('/') + newName;
    result->oldRepo = oldRepo;
    result->newRepo = newRepo;
    result->dir = dir;
    QStringList notes;

    // The folder's own link to the project.
    if (isStandIn(dir)) {
        if (!writeStandIn(dir, newRepo))
            notes << QStringLiteral("couldn't update the folder's note (GitHub forwards the old name, so it still works)");
    } else {
        const QString origin = originUrl(dir);
        static const QRegularExpression tail(QStringLiteral("([/:])([^/:]+)/([^/]+?)(\\.git)?/?$"));
        QString newOrigin = origin;
        newOrigin.replace(tail, QStringLiteral("\\1\\2/") + newRepo.section(QLatin1Char('/'), 1) + QStringLiteral("\\4"));
        QProcess git;
        confineGit(git, dir);
        git.start(QStringLiteral("git"), { QStringLiteral("-C"), dir, QStringLiteral("remote"), QStringLiteral("set-url"),
                                           QStringLiteral("origin"), newOrigin });
        if (!git.waitForFinished(30000) || git.exitCode() != 0)
            notes << QStringLiteral("couldn't update the download's link (GitHub forwards the old address, so it still works)");
    }

    // The folder's name, when it was the project's name.
    const QFileInfo info(dir);
    if (sameName(info.fileName(), oldName)) {
        const QString target = info.absolutePath() + QLatin1Char('/') + newName;
        const bool caseOnly = sameName(newName, info.fileName());
        if (!caseOnly && QFileInfo::exists(target)) {
            notes << QStringLiteral("there is already a folder called %1 here, so this folder kept its name").arg(newName);
        } else {
            const QString step = info.absolutePath() + QStringLiteral("/.") + newName + QStringLiteral(".crow-rename");
            bool ok = caseOnly ? (QDir().rename(dir, step) && QDir().rename(step, target)) : QDir().rename(dir, target);
            if (ok)
                result->dir = target;
            else
                notes << QStringLiteral("couldn't rename the folder here");
        }
    }

    // The helper's notes: which topics it added, and the menus' list.
    State state = State::load(statePath());
    const QString oldKey = oldRepo.toLower();
    if (state.added.contains(oldKey)) {
        state.added.insert(newRepo.toLower(), state.added.take(oldKey));
        state.save(statePath());
    }
    QHash<QString, ProjectInfo> cache = loadProjectsCache(projectsCachePath());
    ProjectInfo info2 = cache.take(dir);
    info2.repo = newRepo;
    info2.url = QStringLiteral("https://github.com/") + newRepo;
    cache.insert(QDir::cleanPath(result->dir), info2);
    saveProjectsCache(projectsCachePath(), cache);

    result->note = notes.join(QStringLiteral("; "));
    return true;
}

} // namespace crow::github
