#include "GithubFeature.h"

#include "CrowPaths.h"
#include "GithubProjects.h"
#include "MenuLayout.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QLoggingCategory>
#include <QPointer>
#include <QSaveFile>
#include <QStandardPaths>
#include <QThreadPool>
#include <QUrl>

Q_LOGGING_CATEGORY(lcGithub, "crow.github")

namespace crow {

namespace {

const QString kCloud = QStringLiteral("folder-crow-cloud");
const QString kProject = QStringLiteral("folder-crow-project");

// The sidebar's bookmarks, found as omanta finds them (PlacesModel).
QString bookmarksFile()
{
    const QString override = qEnvironmentVariable("OMANTA_BOOKMARKS_FILE");
    return override.isEmpty() ? QDir::homePath() + QStringLiteral("/.config/gtk-3.0/bookmarks") : override;
}

// systemctl, or a stand-in for tests (CROW_SYSTEMCTL).
QString systemctl()
{
    const QString override = qEnvironmentVariable("CROW_SYSTEMCTL");
    return override.isEmpty() ? QStringLiteral("systemctl") : override;
}

} // namespace

GithubFeature &GithubFeature::instance()
{
    static GithubFeature *feature = new GithubFeature(github::configPath());
    return *feature;
}

GithubFeature::GithubFeature(const QString &configFile, QObject *parent)
    : QObject(parent)
    , m_configFile(configFile)
{
    load();
    // Hand edits and the service's own file take effect at once. The folder is
    // watched too: an editor saving by rename replaces the file.
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, &GithubFeature::load);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, &GithubFeature::load);
    QDir().mkpath(QFileInfo(m_configFile).absolutePath());
    m_watcher.addPath(QFileInfo(m_configFile).absolutePath());
    if (QFileInfo::exists(m_configFile))
        m_watcher.addPath(m_configFile);

    // The service's note on its last look at GitHub: read off the UI thread
    // every 30 s (and at once), which also ages "checked 2 minutes ago".
    m_statusTimer.setInterval(30000);
    connect(&m_statusTimer, &QTimer::timeout, this, &GithubFeature::readStatus);
    m_statusTimer.start();
    readStatus();
}

void GithubFeature::readStatus()
{
    if (!m_enabled)
        return;
    QPointer<GithubFeature> self(this);
    const QString file = github::SyncStatus::path();
    const QString projectsFile = github::projectsCachePath();
    QThreadPool::globalInstance()->start([self, file, projectsFile] {
        const github::SyncStatus status = github::SyncStatus::load(file);
        const QHash<QString, github::ProjectInfo> projects = github::loadProjectsCache(projectsFile);
        QMetaObject::invokeMethod(QCoreApplication::instance(), [self, status, projects] {
            if (!self)
                return;
            self->m_projects = projects;
            self->setSyncStatus(status);
        }, Qt::QueuedConnection);
    });
}

void GithubFeature::setSyncStatus(const github::SyncStatus &status)
{
    m_status = status;
    m_statusRead = true;
    Q_EMIT statusChanged();   // always: the age in the tooltip moves on
}

QVariantMap GithubFeature::statusInfo() const
{
    if (!m_enabled || !m_statusRead)
        return {};
    const QDateTime now = QDateTime::currentDateTime();
    const auto ago = [&](const QDateTime &t) {
        const qint64 minutes = t.secsTo(now) / 60;
        if (minutes < 1)
            return tr("just now");
        if (minutes < 60)
            return minutes == 1 ? tr("a minute ago") : tr("%1 minutes ago").arg(minutes);
        return QLocale().toString(t, QLocale::ShortFormat);
    };
    QVariantMap out;
    const auto set = [&](const QString &level, const QString &badge, const QString &tip) {
        out.insert(QStringLiteral("level"), level);
        out.insert(QStringLiteral("badge"), badge);
        out.insert(QStringLiteral("tooltip"), tip);
    };
    // The service looks every 10 minutes: much longer means it isn't running.
    const bool stale = m_status.when.isValid() && m_status.when.secsTo(now) > 25 * 60;
    if (!m_status.when.isValid() || stale) {
        set(QStringLiteral("offline"), tr("not running"),
            m_status.when.isValid()
                ? tr("The GitHub helper last checked in %1, so it may have stopped. Switching GitHub Projects off and on in Preferences restarts it.").arg(ago(m_status.when))
                : tr("The GitHub helper hasn't checked in yet. If this lasts more than a minute, switch GitHub Projects off and on in Preferences."));
    } else if (!m_status.reached) {
        set(QStringLiteral("offline"), tr("offline"),
            tr("Can't reach GitHub (%1). Tried %2; moves are sent once it answers.").arg(m_status.problem, ago(m_status.when)));
    } else {
        QStringList tips { tr("In step with GitHub, checked %1.").arg(ago(m_status.when)) };
        if (!m_status.problem.isEmpty())
            tips << tr("Last problem: %1").arg(m_status.problem);
        if (m_status.needsLook > 0)
            tips << (m_status.needsLook == 1 ? tr("1 folder needs a look (run: crow-github status).")
                                             : tr("%1 folders need a look (run: crow-github status).").arg(m_status.needsLook));
        set(QStringLiteral("ok"), QStringLiteral("•"), tips.join(QLatin1Char('\n')));
    }
    return out;
}

void GithubFeature::load()
{
    const github::Config config = github::Config::load(m_configFile);
    if (QFileInfo::exists(m_configFile) && !m_watcher.files().contains(m_configFile))
        m_watcher.addPath(m_configFile);
    const bool enabled = config.error.isEmpty() && config.enabled;
    const QString root = QDir::cleanPath(config.root);
    const QString problem = config.error;
    if (enabled == m_enabled && root == m_root && problem == m_problem)
        return;
    m_enabled = enabled;
    m_root = root;
    m_problem = problem;
    Q_EMIT changed();
}

void GithubFeature::setProblem(const QString &problem)
{
    if (m_problem == problem)
        return;
    m_problem = problem;
    Q_EMIT changed();
}

bool GithubFeature::available() const
{
    return !QStandardPaths::findExecutable(QStringLiteral("gh")).isEmpty() && !program().isEmpty();
}

QString GithubFeature::program()
{
    const QString override = qEnvironmentVariable("CROW_GITHUB_BIN");
    if (!override.isEmpty())
        return override;
    // The dev build (build/omanta beside build/crow/crow-github) first, so a
    // dev build never runs an older installed helper.
    const QString built = QCoreApplication::applicationDirPath() + QStringLiteral("/crow/crow-github");
    if (QFileInfo(built).isExecutable())
        return built;
    return QStandardPaths::findExecutable(QStringLiteral("crow-github"));
}

bool GithubFeature::covers(const QString &path) const
{
    if (!m_enabled || m_root.isEmpty())
        return false;
    const QString clean = QDir::cleanPath(path);
    return clean == m_root || clean.startsWith(m_root + QLatin1Char('/'));
}

void GithubFeature::setEnabled(bool on)
{
    QString error;
    if (!github::setEnabled(m_configFile, on, &error)) {
        setProblem(error);
        return;
    }
    load();
    if (on) {
        QDir().mkpath(m_root);   // the service fills it with stand-ins
        readStatus();
    }
    updateBookmark(on);

    // The service follows the switch (it also checks `enabled` itself).
    auto *process = new QProcess(this);
    connect(process, &QProcess::finished, process, &QObject::deleteLater);
    connect(process, &QProcess::errorOccurred, process, [process](QProcess::ProcessError e) {
        qCWarning(lcGithub) << "systemctl:" << e;
        if (e == QProcess::FailedToStart)
            process->deleteLater();
    });
    process->start(systemctl(), { QStringLiteral("--user"), on ? QStringLiteral("enable") : QStringLiteral("disable"),
                                  QStringLiteral("--now"), QStringLiteral("crow-github.service") });
}

void GithubFeature::updateBookmark(bool on)
{
    // A GTK bookmark ("file:///…/GitHub GitHub"), the sidebar's own kind of
    // entry: it can be moved or removed like any other.
    const QString file = bookmarksFile();
    QStringList lines;
    QFile in(file);
    if (in.open(QIODevice::ReadOnly))
        lines = QString::fromUtf8(in.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    in.close();
    const QString url = QUrl::fromLocalFile(m_root).toString(QUrl::FullyEncoded);
    const QString line = url + QLatin1Char(' ') + QFileInfo(m_root).fileName();
    const auto isOurs = [&](const QString &l) { return l == url || l.startsWith(url + QLatin1Char(' ')); };
    const bool present = std::any_of(lines.cbegin(), lines.cend(), isOurs);
    // Only a bookmark this switch added is ever taken away again: one the
    // owner made themselves stays, on or off.
    const QString marker = dataDir() + QStringLiteral("/github-bookmark-added");
    if (on) {
        if (present)
            return;
        lines << line;
        QDir().mkpath(dataDir());
        QFile mark(marker);
        if (mark.open(QIODevice::WriteOnly))
            mark.write(url.toUtf8() + '\n');
    } else {
        QFile mark(marker);
        const bool added = mark.open(QIODevice::ReadOnly) && QString::fromUtf8(mark.readAll()).trimmed() == url;
        mark.close();
        QFile::remove(marker);
        if (!added || !present)
            return;
        lines.removeIf(isOurs);
    }
    QDir().mkpath(QFileInfo(file).absolutePath());
    QSaveFile out(file);
    if (!out.open(QIODevice::WriteOnly))
        return;
    out.write(lines.join(QLatin1Char('\n')).toUtf8() + (lines.isEmpty() ? "" : "\n"));
    out.commit();
}

QVariantList GithubFeature::menuEntries(const QString &menu, const MenuContext &context) const
{
    if (!m_enabled || (menu != QLatin1String("file") && menu != QLatin1String("folder")) || context.items.isEmpty())
        return {};
    int standIns = 0, projects = 0, groups = 0;
    for (const MenuContext::Item &item : context.items) {
        if (!item.isDir || !covers(item.path) || QDir::cleanPath(item.path) == m_root)
            return {};   // only folders inside the GitHub folder
        if (item.github == QLatin1String("standin"))
            ++standIns;
        else if (item.github == QLatin1String("project"))
            ++projects;
        else
            ++groups;
    }
    const auto entry = [&](const QString &key, const QString &label, const QString &icon) {
        return QVariantMap { { QStringLiteral("type"), QStringLiteral("command") },
                             { QStringLiteral("key"), key },
                             { QStringLiteral("label"), label },
                             { QStringLiteral("icon"), icon },
                             { QStringLiteral("confirm"), false },
                             { QStringLiteral("count"), int(context.items.size()) } };
    };
    QVariantList out;
    out << QVariantMap { { QStringLiteral("type"), QStringLiteral("separator") } };
    if (standIns + groups > 0)
        out << entry(QStringLiteral("github/download"),
                     groups > 0 ? tr("Download from GitHub (Everything Inside)") : tr("Download from GitHub"),
                     QStringLiteral("folder-download-symbolic"));
    if (projects > 0 && standIns == 0 && groups == 0)
        out << entry(QStringLiteral("github/remove"), tr("Remove Download (Keep on GitHub)"),
                     QStringLiteral("user-trash-symbolic"));
    if (context.items.size() == 1 && groups == 0)
        out << entry(QStringLiteral("github/open"), tr("Open on GitHub"), QStringLiteral("web-browser-symbolic"));
    // Public / private: one project at a time, always confirmed. Known from
    // the service's last look (no network here); not offered for archived ones.
    if (context.items.size() == 1 && groups == 0) {
        const auto it = m_projects.constFind(QDir::cleanPath(context.items.first().path));
        if (it != m_projects.constEnd() && !it->archived) {
            const QString name = QFileInfo(context.items.first().path).fileName();
            QVariantMap e = it->isPrivate
                ? entry(QStringLiteral("github/public"), tr("Make Public on GitHub…"), QStringLiteral("security-low-symbolic"))
                : entry(QStringLiteral("github/private"), tr("Make Private on GitHub…"), QStringLiteral("security-high-symbolic"));
            QVariantMap rename = entry(QStringLiteral("github/rename"), tr("Rename on GitHub…"), QStringLiteral("edit-rename-symbolic"));
            const QString repoName = it->repo.section(QLatin1Char('/'), 1);
            const QString owner = it->repo.section(QLatin1Char('/'), 0, 0);
            rename.insert(QStringLiteral("ask"), true);
            rename.insert(QStringLiteral("askPrompt"), tr("New name on GitHub for “%1”").arg(repoName));
            rename.insert(QStringLiteral("askInitial"), repoName);
            rename.insert(QStringLiteral("confirm"), true);
            rename.insert(QStringLiteral("confirmButton"), tr("Rename"));
            // {name}: what the owner types.
            rename.insert(QStringLiteral("confirmMessage"),
                tr("Rename “%1” to “{name}” on GitHub?\n\nIts address becomes https://github.com/%2/{name}. "
                   "GitHub sends the old address on to the new one, but links written out by hand "
                   "(in a README, or an install command) may need changing. The folder here is renamed to match.\n\n"
                   "Now: %3").arg(repoName, owner, it->url));
            out << rename;
            e.insert(QStringLiteral("confirm"), true);
            e.insert(QStringLiteral("confirmButton"), it->isPrivate ? tr("Make Public") : tr("Make Private"));
            e.insert(QStringLiteral("confirmMessage"), it->isPrivate
                ? tr("Make “%1” public on GitHub?\n\nAnyone will be able to see its code and its whole history, "
                     "including anything secret (passwords, keys) that was ever saved in it.\n\n%2").arg(name, it->url)
                : tr("Make “%1” private on GitHub?\n\nOnly you will be able to see it. Its stars and watchers are "
                     "removed, and links to it from elsewhere stop working for other people.\n\n%2").arg(name, it->url));
            out << e;
        }
    }
    return out.size() > 1 ? out : QVariantList {};
}

QString GithubFeature::run(const QString &key, const MenuContext &context)
{
    QStringList paths;
    for (const MenuContext::Item &item : context.items)
        if (covers(item.path))
            paths << QDir::cleanPath(item.path);
    if (paths.isEmpty())
        return tr("That's not in the GitHub folder any more.");
    if (program().isEmpty())
        return tr("crow-github isn't installed.");

    if (key == QLatin1String("github/open")) {
        if (!QProcess::startDetached(program(), { QStringLiteral("open"), paths.first() }))
            return tr("Couldn't open the project's page.");
        return {};
    }
    if (m_job)
        return tr("Still busy with the last GitHub job: try again when it's done.");
    if (key == QLatin1String("github/download"))
        startJob(QStringList { QStringLiteral("download") } + paths, context.folder);
    else if (key == QLatin1String("github/remove"))
        startJob(QStringList { QStringLiteral("remove-download") } + paths, context.folder);
    else if (key == QLatin1String("github/rename")) {
        if (context.input.trimmed().isEmpty())
            return tr("No new name given.");
        startJob({ QStringLiteral("rename"), paths.first(), context.input.trimmed() }, context.folder);
    } else if (key == QLatin1String("github/public") || key == QLatin1String("github/private"))
        startJob({ QStringLiteral("visibility"), paths.first(),
                   key == QLatin1String("github/public") ? QStringLiteral("public") : QStringLiteral("private") },
                 context.folder);
    else
        return tr("That menu item has changed; open the menu again.");
    return {};
}

void GithubFeature::startJob(const QStringList &args, const QString &folder)
{
    m_job = new QProcess(this);
    m_lastLine.clear();
    m_job->setProgram(program());
    m_job->setArguments(args);
    m_job->setProcessChannelMode(QProcess::MergedChannels);
    connect(m_job, &QProcess::readyRead, this, [this] {
        while (m_job && m_job->canReadLine()) {
            const QString line = QString::fromUtf8(m_job->readLine()).trimmed();
            if (line.isEmpty() || line.startsWith(QLatin1String("crow-github:")))
                continue;
            m_lastLine = line;
            Q_EMIT message(line);
        }
    });
    const auto done = [this, folder](const QString &finalLine) {
        if (!m_job)
            return;
        m_job->deleteLater();
        m_job = nullptr;
        Q_EMIT busyChanged();
        if (!finalLine.isEmpty())
            Q_EMIT message(finalLine);
        readStatus();   // a visibility change shows in the next menu
        Q_EMIT jobFinished(folder);
    };
    connect(m_job, &QProcess::finished, this, [this, done] {
        const QString rest = QString::fromUtf8(m_job->readAll()).trimmed();
        QString last = rest.isEmpty() ? m_lastLine : rest.section(QLatin1Char('\n'), -1);
        if (last.startsWith(QLatin1String("crow-github: ")))
            last = last.mid(13);
        done(last);
    });
    connect(m_job, &QProcess::errorOccurred, this, [done](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart)
            done(tr("crow-github couldn't be started."));
    });
    m_job->start();
    Q_EMIT busyChanged();
}

void GithubFeature::markFolders(QObject *model, const QString &dir, const QStringList &folderNames) const
{
    if (folderNames.isEmpty() || !covers(dir))
        return;
    QPointer<QObject> target(model);
    QThreadPool::globalInstance()->start([target, dir, folderNames] {
        QVariantMap hints;
        for (const QString &name : folderNames) {
            const QString path = dir + QLatin1Char('/') + name;
            if (QFileInfo::exists(path + QStringLiteral("/.crow-github")))
                hints.insert(name, kCloud);
            else if (QFileInfo::exists(path + QStringLiteral("/.git")))
                hints.insert(name, kProject);
        }
        if (hints.isEmpty())
            return;
        QMetaObject::invokeMethod(QCoreApplication::instance(), [target, dir, hints] {
            if (target && QDir::cleanPath(target->property("path").toString()) == QDir::cleanPath(dir))
                QMetaObject::invokeMethod(target, "crowSetIconHints", Q_ARG(QVariantMap, hints));
        }, Qt::QueuedConnection);
    });
}

} // namespace crow
