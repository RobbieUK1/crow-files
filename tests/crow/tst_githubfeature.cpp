// crow-files: GitHub projects in Crow Files (phase 7 step 3): the Preferences
// switch, the right-click items, the jobs and the folder marks. Temp folders
// and stand-in programs only.

#include "GithubFeature.h"
#include "GithubProjects.h"
#include "MenuLayout.h"

#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

using namespace crow;

namespace {

void writeFile(const QString &path, const QByteArray &text, bool executable = false)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(text);
    f.close();
    if (executable)
        QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
}

QByteArray readFile(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

MenuContext context(const QString &folder, const QList<std::pair<QString, QString>> &items)
{
    MenuContext c;
    c.folder = folder;
    for (const auto &[path, github] : items) {
        MenuContext::Item item;
        item.path = path;
        item.isDir = true;
        item.github = github;
        c.items << item;
    }
    return c;
}

QStringList labels(const QVariantList &entries)
{
    QStringList out;
    for (const QVariant &v : entries) {
        const QVariantMap m = v.toMap();
        out << (m.value(QStringLiteral("type")) == QLatin1String("separator") ? QStringLiteral("|")
                                                                               : m.value(QStringLiteral("label")).toString());
    }
    return out;
}

} // namespace

// Stands in for omanta's DirectoryModel: a path and the hint slot.
class FakeModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString path MEMBER path)
public:
    QString path;
    QVariantMap hints;
    Q_INVOKABLE void crowSetIconHints(const QVariantMap &h) { hints.insert(h); }
};

class TestGithubFeature : public QObject
{
    Q_OBJECT

    QTemporaryDir m_tmp;
    QString m_root;
    QString m_config;

private Q_SLOTS:
    void initTestCase()
    {
        QVERIFY(m_tmp.isValid());
        m_root = m_tmp.filePath(QStringLiteral("GitHub"));
        m_config = m_tmp.filePath(QStringLiteral("github.toml"));
        qputenv("CROW_GITHUB_STATE", m_tmp.filePath(QStringLiteral("data/github-state.json")).toUtf8());
        qputenv("XDG_DATA_HOME", m_tmp.filePath(QStringLiteral("data")).toUtf8());
        qputenv("OMANTA_BOOKMARKS_FILE", m_tmp.filePath(QStringLiteral("config/gtk-3.0/bookmarks")).toUtf8());
        writeFile(m_config, QStringLiteral("root = \"%1\"\n").arg(m_root).toUtf8());
    }

    void offByDefault()
    {
        GithubFeature feature(m_config);
        QVERIFY(!feature.enabled());
        QVERIFY(!feature.covers(m_root + QStringLiteral("/a")));
        QVERIFY(feature.menuEntries(QStringLiteral("folder"),
                                    context(m_root, { { m_root + QStringLiteral("/a"), QStringLiteral("standin") } })).isEmpty());
    }

    void switchingOn()
    {
        const QString log = m_tmp.filePath(QStringLiteral("systemctl.log"));
        const QString fake = m_tmp.filePath(QStringLiteral("systemctl"));
        writeFile(fake, QStringLiteral("#!/bin/sh\necho \"$*\" >> '%1'\n").arg(log).toUtf8(), true);
        qputenv("CROW_SYSTEMCTL", fake.toUtf8());

        GithubFeature feature(m_config);
        QSignalSpy changed(&feature, &GithubFeature::changed);
        feature.setEnabled(true);
        QVERIFY(feature.enabled());
        QVERIFY(changed.count() >= 1);
        QVERIFY(QFileInfo(m_root).isDir());
        QVERIFY(github::Config::load(m_config).enabled);
        QVERIFY(readFile(m_config).startsWith(QStringLiteral("root = \"%1\"").arg(m_root).toUtf8()));   // the owner's line kept
        QTRY_COMPARE(readFile(log), QByteArray("--user enable --now crow-github.service\n"));
        const QString bookmarks = m_tmp.filePath(QStringLiteral("config/gtk-3.0/bookmarks"));
        QCOMPARE(readFile(bookmarks), (QUrl::fromLocalFile(m_root).toString() + QStringLiteral(" GitHub\n")).toUtf8());

        // Twice: one bookmark. Off: gone, the owner's other bookmarks kept.
        feature.setEnabled(true);
        QCOMPARE(readFile(bookmarks).count('\n'), 1);
        writeFile(bookmarks, readFile(bookmarks) + "file:///elsewhere Mine\n");
        feature.setEnabled(false);
        QVERIFY(!feature.enabled());
        QCOMPARE(readFile(bookmarks), QByteArray("file:///elsewhere Mine\n"));
        QTRY_VERIFY(readFile(log).endsWith("--user disable --now crow-github.service\n"));

        // A bookmark the owner made themselves is never taken away.
        writeFile(bookmarks, (QUrl::fromLocalFile(m_root).toString() + QStringLiteral("\n")).toUtf8());
        feature.setEnabled(true);
        QCOMPARE(readFile(bookmarks).count('\n'), 1);   // no second one either
        feature.setEnabled(false);
        QCOMPARE(readFile(bookmarks), (QUrl::fromLocalFile(m_root).toString() + QStringLiteral("\n")).toUtf8());

        feature.setEnabled(true);   // on for the tests below
        qunsetenv("CROW_SYSTEMCTL");
    }

    void menuItems()
    {
        GithubFeature feature(m_config);
        QVERIFY(feature.enabled());
        const QString f = QStringLiteral("folder");
        const QString a = m_root + QStringLiteral("/Omarchy/a"), b = m_root + QStringLiteral("/Omarchy/b");
        const QString group = m_root + QStringLiteral("/Omarchy");

        QCOMPARE(labels(feature.menuEntries(f, context(group, { { a, QStringLiteral("standin") } }))),
                 (QStringList { QStringLiteral("|"), QStringLiteral("Download from GitHub"), QStringLiteral("Open on GitHub") }));
        QCOMPARE(labels(feature.menuEntries(f, context(m_root, { { group, QString() } }))),
                 (QStringList { QStringLiteral("|"), QStringLiteral("Download from GitHub (Everything Inside)") }));
        QCOMPARE(labels(feature.menuEntries(f, context(group, { { a, QStringLiteral("project") } }))),
                 (QStringList { QStringLiteral("|"), QStringLiteral("Remove Download (Keep on GitHub)"), QStringLiteral("Open on GitHub") }));
        QCOMPARE(labels(feature.menuEntries(f, context(group, { { a, QStringLiteral("project") }, { b, QStringLiteral("project") } }))),
                 (QStringList { QStringLiteral("|"), QStringLiteral("Remove Download (Keep on GitHub)") }));
        QCOMPARE(labels(feature.menuEntries(f, context(group, { { a, QStringLiteral("project") }, { b, QStringLiteral("standin") } }))),
                 (QStringList { QStringLiteral("|"), QStringLiteral("Download from GitHub") }));

        // Public / private, from the service's last look; always confirmed, with the link.
        feature.setProjects({ { a, github::ProjectInfo { QStringLiteral("me/a"), QStringLiteral("https://github.com/me/a"), true, false } },
                              { b, github::ProjectInfo { QStringLiteral("me/b"), QStringLiteral("https://github.com/me/b"), false, true } } });
        const QVariantList withVis = feature.menuEntries(f, context(group, { { a, QStringLiteral("standin") } }));
        QCOMPARE(labels(withVis).last(), QStringLiteral("Make Public on GitHub…"));
        const QVariantMap pub = withVis.last().toMap();
        QVERIFY(pub.value(QStringLiteral("confirm")).toBool());
        QCOMPARE(pub.value(QStringLiteral("confirmButton")).toString(), QStringLiteral("Make Public"));
        QVERIFY(pub.value(QStringLiteral("confirmMessage")).toString().contains(QStringLiteral("https://github.com/me/a")));
        // Rename on GitHub…: asks for the name (starting from the current one), then confirms.
        const QVariantMap ren = withVis.at(withVis.size() - 2).toMap();
        QCOMPARE(ren.value(QStringLiteral("label")).toString(), QStringLiteral("Rename on GitHub…"));
        QVERIFY(ren.value(QStringLiteral("ask")).toBool() && ren.value(QStringLiteral("confirm")).toBool());
        QCOMPARE(ren.value(QStringLiteral("askInitial")).toString(), QStringLiteral("a"));
        QVERIFY(ren.value(QStringLiteral("confirmMessage")).toString().contains(QStringLiteral("https://github.com/me/{name}")));
        QVERIFY(!labels(feature.menuEntries(f, context(group, { { b, QStringLiteral("standin") } }))).join(QString()).contains(QStringLiteral("GitHub…")));   // archived: neither
        feature.setProjects({ { a, github::ProjectInfo { QStringLiteral("me/a"), QStringLiteral("https://github.com/me/a"), false, false } } });
        QCOMPARE(labels(feature.menuEntries(f, context(group, { { a, QStringLiteral("project") } }))).last(), QStringLiteral("Make Private on GitHub…"));
        QCOMPARE(labels(feature.menuEntries(f, context(group, { { a, QStringLiteral("project") }, { b, QStringLiteral("project") } }))),
                 (QStringList { QStringLiteral("|"), QStringLiteral("Remove Download (Keep on GitHub)") }));   // one at a time
        feature.setProjects({});

        // Nothing outside the folder, on the folder itself, or on a file.
        QVERIFY(feature.menuEntries(f, context(QDir::homePath(), { { m_tmp.filePath(QStringLiteral("x")), QString() } })).isEmpty());
        QVERIFY(feature.menuEntries(f, context(m_tmp.path(), { { m_root, QString() } })).isEmpty());
        MenuContext file = context(group, { { a + QStringLiteral(".txt"), QString() } });
        file.items[0].isDir = false;
        QVERIFY(feature.menuEntries(QStringLiteral("file"), file).isEmpty());
        QVERIFY(feature.menuEntries(QStringLiteral("empty"), context(group, {})).isEmpty());
    }

    void menusTomlShowsThem()
    {
        // The real context menu's layout carries them, after the owner's own items.
        qputenv("CROW_GITHUB_FILE", m_config.toUtf8());
        MenuLayout layout(m_tmp.filePath(QStringLiteral("menus.toml")));   // no such file: omanta's menus
        const QVariantList entries = layout.layout(QStringLiteral("folder"),
            context(m_root, { { m_root + QStringLiteral("/Omarchy"), QString() } }));
        QCOMPARE(entries.last().toMap().value(QStringLiteral("key")).toString(), QStringLiteral("github/download"));
    }

    void downloadJob()
    {
        const QString fake = m_tmp.filePath(QStringLiteral("crow-github"));
        const QString args = m_tmp.filePath(QStringLiteral("args"));
        writeFile(fake, QStringLiteral("#!/bin/sh\necho \"$*\" > '%1'\necho 'Downloading 1 of 2: a…'\n"
                                       "echo 'Downloading 2 of 2: b…'\necho 'Downloaded 2 projects.'\n").arg(args).toUtf8(), true);
        qputenv("CROW_GITHUB_BIN", fake.toUtf8());
        GithubFeature feature(m_config);
        QSignalSpy messages(&feature, &GithubFeature::message);
        QSignalSpy finished(&feature, &GithubFeature::jobFinished);
        const QString group = m_root + QStringLiteral("/Omarchy");

        QCOMPARE(feature.run(QStringLiteral("github/download"), context(m_root, { { group, QString() } })), QString());
        QVERIFY(feature.busy());
        QCOMPARE(feature.run(QStringLiteral("github/download"), context(m_root, { { group, QString() } })).isEmpty(), false);   // one at a time
        QTRY_COMPARE(finished.count(), 1);
        QCOMPARE(finished.first().first().toString(), m_root);
        QVERIFY(!feature.busy());
        QCOMPARE(readFile(args), QStringLiteral("download %1\n").arg(group).toUtf8());
        QStringList lines;
        for (const auto &m : messages)
            lines << m.first().toString();
        QVERIFY(lines.contains(QStringLiteral("Downloading 2 of 2: b…")));
        QCOMPARE(lines.last(), QStringLiteral("Downloaded 2 projects."));

        // Outside the folder: refused, nothing run.
        QVERIFY(!feature.run(QStringLiteral("github/remove"), context(QDir::homePath(), { { QDir::homePath(), QString() } })).isEmpty());
        qunsetenv("CROW_GITHUB_BIN");
    }

    void marks()
    {
        GithubFeature feature(m_config);
        const QString dir = m_root + QStringLiteral("/Marks");
        writeFile(dir + QStringLiteral("/standin/.crow-github"), "repo = \"me/standin\"\n");
        writeFile(dir + QStringLiteral("/project/.git/config"), "");
        QDir().mkpath(dir + QStringLiteral("/group"));
        FakeModel model;
        model.path = dir;
        feature.markFolders(&model, dir, { QStringLiteral("standin"), QStringLiteral("project"), QStringLiteral("group") });
        QTRY_COMPARE(model.hints.size(), 2);
        QCOMPARE(model.hints.value(QStringLiteral("standin")).toString(), QStringLiteral("folder-crow-cloud"));
        QCOMPARE(model.hints.value(QStringLiteral("project")).toString(), QStringLiteral("folder-crow-project"));

        // Moved on to another folder before the answer came: not applied.
        FakeModel elsewhere;
        elsewhere.path = m_root;
        feature.markFolders(&elsewhere, dir, { QStringLiteral("standin") });
        elsewhere.path = m_root + QStringLiteral("/Other");
        QTest::qWait(200);
        QVERIFY(elsewhere.hints.isEmpty());
    }

    void sidebarStatus()
    {
        GithubFeature feature(m_config);
        QVERIFY(feature.enabled());
        github::SyncStatus status;

        feature.setSyncStatus(status);   // never checked in
        QCOMPARE(feature.statusInfo().value(QStringLiteral("badge")).toString(), QStringLiteral("not running"));

        status.when = QDateTime::currentDateTime().addSecs(-120);
        status.reached = true;
        feature.setSyncStatus(status);
        QVariantMap info = feature.statusInfo();
        QCOMPARE(info.value(QStringLiteral("level")).toString(), QStringLiteral("ok"));
        QCOMPARE(info.value(QStringLiteral("badge")).toString(), QStringLiteral("•"));
        QVERIFY(info.value(QStringLiteral("tooltip")).toString().contains(QStringLiteral("2 minutes ago")));

        status.problem = QStringLiteral("broken: couldn't change topics");
        status.needsLook = 2;
        feature.setSyncStatus(status);
        const QString tip = feature.statusInfo().value(QStringLiteral("tooltip")).toString();
        QVERIFY(tip.contains(QStringLiteral("Last problem: broken")));
        QVERIFY(tip.contains(QStringLiteral("2 folders need a look")));

        status.reached = false;
        status.problem = QStringLiteral("not signed in to GitHub (run: gh auth login)");
        feature.setSyncStatus(status);
        info = feature.statusInfo();
        QCOMPARE(info.value(QStringLiteral("level")).toString(), QStringLiteral("offline"));
        QCOMPARE(info.value(QStringLiteral("badge")).toString(), QStringLiteral("offline"));
        QVERIFY(info.value(QStringLiteral("tooltip")).toString().contains(QStringLiteral("gh auth login")));

        // Nothing for an hour: the service has stopped.
        status.when = QDateTime::currentDateTime().addSecs(-3600);
        status.reached = true;
        feature.setSyncStatus(status);
        QCOMPARE(feature.statusInfo().value(QStringLiteral("badge")).toString(), QStringLiteral("not running"));

        // Read from the service's file.
        status.when = QDateTime::currentDateTime();
        QVERIFY(status.save(github::SyncStatus::path()));
        GithubFeature fresh(m_config);
        QTRY_COMPARE(fresh.statusInfo().value(QStringLiteral("badge")).toString(), QStringLiteral("•"));
    }
};

QTEST_GUILESS_MAIN(TestGithubFeature)
#include "tst_githubfeature.moc"
