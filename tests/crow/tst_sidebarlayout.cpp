// crow-files: sidebar.toml (spec: "Sidebar"), phase 5 step 1: parsing, how
// entries are matched, and what the sidebar shows over a made-up copy of
// omanta's places list. Temp files only.

#include "SidebarLayout.h"

#include <QAbstractItemModelTester>
#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

using crow::SidebarConfig;
using crow::SidebarLayout;
using crow::SidebarModel;
using crow::SidebarPlace;

namespace {

enum { NameRole = Qt::UserRole + 1, LocationRole, IconSourceRole, SectionRole, MountableRole, EjectableRole, PlaceholderRole };

// The shape of omanta's PlacesModel: same role names, made-up rows.
class FakePlaces : public QAbstractListModel
{
public:
    struct Place { QString name, location, section; };
    QList<Place> places;

    FakePlaces()
    {
        const QString home = QDir::homePath();
        places = { { "Home", home, "Places" }, { "Recent", "recent:///", "Places" },
                   { "Starred", "starred:///", "Places" }, { "Network", "network:///", "Places" },
                   { "Trash", "trash:///", "Places" }, { "Downloads", home + "/Downloads", "Bookmarks" },
                   { "Work", home + "/Work", "Bookmarks" }, { "GoogleDrive", home + "/GoogleDrive", "Bookmarks" },
                   { "32 GB Volume", QString(), "Devices" } };
    }
    int rowCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : int(places.size()); }
    QVariant data(const QModelIndex &index, int role) const override
    {
        const Place &p = places.at(index.row());
        switch (role) {
        case NameRole: return p.name;
        case LocationRole: return p.location;
        case IconSourceRole: return QStringLiteral("image://fileicon/folder");
        case SectionRole: return p.section;
        case MountableRole: case EjectableRole: case PlaceholderRole: return false;
        }
        return {};
    }
    QHash<int, QByteArray> roleNames() const override
    {
        return { { NameRole, "name" }, { LocationRole, "location" }, { IconSourceRole, "iconSource" },
                 { SectionRole, "section" }, { MountableRole, "mountable" },
                 { EjectableRole, "ejectable" }, { PlaceholderRole, "placeholder" } };
    }
    void add(const QString &name, const QString &location, const QString &section)
    {
        beginInsertRows({}, rowCount(), rowCount());
        places.append({ name, location, section });
        endInsertRows();
    }
    void removeLast()
    {
        beginRemoveRows({}, rowCount() - 1, rowCount() - 1);
        places.removeLast();
        endRemoveRows();
    }
    // As PlacesModel::moveBookmark.
    void move(int from, int to)
    {
        beginMoveRows({}, from, from, {}, to > from ? to + 1 : to);
        places.move(from, to);
        endMoveRows();
    }
};

} // namespace

class TestSidebarLayout : public QObject
{
    Q_OBJECT

    QTemporaryDir m_dir;
    int m_n = 0;

    QString freshPath() { return m_dir.filePath(QStringLiteral("sidebar-%1.toml").arg(++m_n)); }

    static void write(const QString &file, const QByteArray &text)
    {
        QFile f(file);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(text);
    }

    // "group:name" per row, folded rows marked.
    static QStringList rows(QAbstractItemModel *m)
    {
        const QHash<int, QByteArray> roles = m->roleNames();
        const int name = roles.key("name"), group = roles.key("group"), folded = roles.key("folded");
        QStringList out;
        for (int r = 0; r < m->rowCount(); ++r) {
            const QModelIndex i = m->index(r, 0);
            out << i.data(group).toString() + QLatin1Char(':') + i.data(name).toString()
                       + (i.data(folded).toBool() ? QStringLiteral(" (folded)") : QString());
        }
        return out;
    }

    static QString parseError(const QByteArray &text)
    {
        SidebarConfig c;
        QString error;
        return SidebarConfig::parse(text, &c, &error) ? QString() : error;
    }

private Q_SLOTS:
    void parsesAndRejects()
    {
        SidebarConfig c;
        QString error;
        QVERIFY2(SidebarConfig::parse("headers = true\n[[section]]\nid = \"cloud\"\nname = \"Cloud\"\n"
                                      "[[entry]]\nmatch = \"trash\"\nname = \"Bin\"\npinned = true\n"
                                      "[[entry]]\npath = \"~/x\"\nsection = \"cloud\"\n",
                                      &c, &error),
                 qPrintable(error));
        QVERIFY(c.headers);
        QCOMPARE(c.sections.size(), 1);
        QCOMPARE(c.entries.size(), 2);
        QCOMPARE(c.sectionOrder(), (QStringList { "cloud", "places", "bookmarks", "devices" }));

        // An empty file, and the template (all comments), change nothing.
        QVERIFY(SidebarConfig::parse("", &c, &error));
        QVERIFY(SidebarConfig::parse(SidebarConfig::templateText(), &c, &error));
        QVERIFY(c.entries.isEmpty() && c.sections.isEmpty());

        // Mistakes say which line.
        QVERIFY(parseError("[[entry]]\nname = \"x\"\n").contains("needs one of"));
        QVERIFY(parseError("[[entry]]\nmatch = \"a\"\npath = \"/b\"\n").contains("needs one of"));
        QVERIFY(parseError("[[entry]]\nmatch = \"a\"\nsection = \"cloud\"\n").startsWith("line 3"));
        QVERIFY(parseError("[[entry]]\npath = \"relative\"\n").contains("full folder path"));
        QVERIFY(parseError("[[section]]\nid = \"Cloud Stuff\"\n").contains("one lower-case word"));
        QVERIFY(parseError("[[section]]\nid = \"a\"\n[[section]]\nid = \"a\"\n").contains("twice"));
        QVERIFY(parseError("colour = 1\n").contains("unknown setting"));
        QVERIFY(parseError("[[entry]]\nmatch = \"x\"\nhidden = \"yes\"\n").startsWith("line 3"));
        QVERIFY(parseError("[[entry]\n").startsWith("line 1"));
    }

    void savedSearches()
    {
        SidebarConfig c;
        QString error;
        QVERIFY2(SidebarConfig::parse("[[entry]]\nsearch = \"~/GoogleDrive\"\nname = \"Drive photos\"\n"
                                      "type = \"Pictures\"\nchanged = \"week\"\n"
                                      "[[entry]]\nsearch = \"/srv\"\nname = \"Invoices\"\ntext = \"invoice\"\nsubfolders = false\n",
                                      &c, &error),
                 qPrintable(error));
        QCOMPARE(c.entries.at(0).type, QStringLiteral("pictures"));
        QCOMPARE(c.entries.at(0).changed, QStringLiteral("week"));
        QVERIFY(c.entries.at(0).subfolders);
        QCOMPARE(c.entries.at(1).text, QStringLiteral("invoice"));
        QVERIFY(!c.entries.at(1).subfolders);

        QVERIFY(parseError("[[entry]]\nsearch = \"/x\"\nname = \"a\"\n").contains("needs text, type or changed"));
        QVERIFY(parseError("[[entry]]\nsearch = \"/x\"\ntype = \"pictures\"\n").contains("needs a name"));
        QVERIFY(parseError("[[entry]]\nsearch = \"/x\"\nname = \"a\"\ntype = \"photos\"\n").startsWith("line 4: type should be one of"));
        QVERIFY(parseError("[[entry]]\nsearch = \"/x\"\nname = \"a\"\nchanged = \"fortnight\"\n").contains("changed should be one of"));
        QVERIFY(parseError("[[entry]]\npath = \"/x\"\ntype = \"pictures\"\n").contains("are for saved searches"));
        QVERIFY(parseError("[[entry]]\nsearch = \"/x\"\npath = \"/y\"\n").contains("needs one of"));

        FakePlaces places;
        const QString path = freshPath();
        write(path, "[[section]]\nid = \"cloud\"\nname = \"Cloud\"\n"
                    "[[entry]]\nsearch = \"~/GoogleDrive\"\nname = \"Drive photos this week\"\n"
                    "type = \"pictures\"\nchanged = \"week\"\nsection = \"cloud\"\n");
        SidebarLayout layout(path, path + ".folded");
        SidebarModel model(&places, &layout);
        const QHash<int, QByteArray> roles = model.roleNames();
        QCOMPARE(rows(&model).first(), QStringLiteral("cloud:Drive photos this week"));
        const QVariantMap search = model.index(0, 0).data(roles.key("search")).toMap();
        QCOMPARE(search.value("folder").toString(), QDir::homePath() + "/GoogleDrive");
        QCOMPARE(search.value("type").toString(), QStringLiteral("pictures"));
        QCOMPARE(search.value("changed").toString(), QStringLiteral("week"));
        QCOMPARE(search.value("text").toString(), QString());
        QCOMPARE(search.value("subfolders").toBool(), true);
        QVERIFY(model.index(0, 0).data(roles.key("iconSource")).toString().contains("system-search"));
        QVERIFY(model.index(1, 0).data(roles.key("search")).toMap().isEmpty()); // Home
    }

    void matching()
    {
        const SidebarPlace trash { "Trash", "trash:///", "Places" };
        const SidebarPlace home { "Home", QDir::homePath(), "Places" };
        const SidebarPlace work { "My Work", QDir::homePath() + "/Work", "Bookmarks" };
        const SidebarPlace stick { "32 GB Volume", QString(), "Devices" };
        const SidebarPlace nas { "plex on nas", "smb://nas.local/plex", "Bookmarks" };
        QVERIFY(crow::sidebarMatches("trash", trash));
        QVERIFY(crow::sidebarMatches("home", home));
        QVERIFY(!crow::sidebarMatches("home", work));
        QVERIFY(crow::sidebarMatches("~/Work", work));
        QVERIFY(crow::sidebarMatches("~/Work/", work));
        QVERIFY(crow::sidebarMatches("file://" + QDir::homePath() + "/Work", work));
        QVERIFY(crow::sidebarMatches("my work", work)); // by name, any case
        QVERIFY(crow::sidebarMatches("32 GB Volume", stick));
        QVERIFY(!crow::sidebarMatches("~/Work", stick));
        QVERIFY(crow::sidebarMatches("smb://nas.local/plex/", nas));
    }

    void unchangedWithoutAFile()
    {
        FakePlaces places;
        SidebarLayout layout(freshPath(), freshPath() + ".folded");
        SidebarModel model(&places, &layout);
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        QCOMPARE(rows(&model), (QStringList { "places:Home", "places:Recent", "places:Starred", "places:Network",
                                              "places:Trash", "bookmarks:Downloads", "bookmarks:Work",
                                              "bookmarks:GoogleDrive", "devices:32 GB Volume" }));
        const QModelIndex first = model.index(0, 0);
        QCOMPARE(first.data(model.roleNames().key("sourceRow")).toInt(), 0);
        QCOMPARE(model.sectionInfo("places").value("header").toBool(), false);
        QCOMPARE(model.sectionInfo("places").value("first").toBool(), true);
        QCOMPARE(model.sectionInfo("bookmarks").value("first").toBool(), false);
    }

    // Renamed, re-iconed, hidden, moved to a new section, pinned, a folder
    // added, a section hidden; then the file emptied puts it all back.
    void arrangesAndRestores()
    {
        FakePlaces places;
        const QString path = freshPath();
        write(path, "[[section]]\nid = \"cloud\"\nname = \"Cloud\"\n"
                    "[[section]]\nid = \"places\"\n"
                    "[[section]]\nid = \"devices\"\nhidden = true\n"
                    "[[entry]]\nmatch = \"trash\"\nname = \"Bin\"\nicon = \"user-trash\"\npinned = true\n"
                    "[[entry]]\nmatch = \"recent\"\nhidden = true\n"
                    "[[entry]]\nmatch = \"~/GoogleDrive\"\nsection = \"cloud\"\n"
                    "[[entry]]\npath = \"~/GoogleDrive/eBay Photos\"\nsection = \"cloud\"\npinned = true\n"
                    "[[entry]]\npath = \"/srv/scans\"\nname = \"Scans\"\n"
                    "[[entry]]\nmatch = \"work\"\npinned = true\n");
        SidebarLayout layout(path, path + ".folded");
        QVERIFY2(layout.problem().isEmpty(), qPrintable(layout.problem()));
        SidebarModel model(&places, &layout);
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        QCOMPARE(rows(&model), (QStringList { "cloud:eBay Photos", "cloud:GoogleDrive", "places:Bin", "places:Home",
                                              "places:Starred", "places:Network", "places:Scans", "bookmarks:Work",
                                              "bookmarks:Downloads" }));
        const QHash<int, QByteArray> roles = model.roleNames();
        const QModelIndex bin = model.index(2, 0);
        QCOMPARE(bin.data(roles.key("iconSource")).toString(), QStringLiteral("image://fileicon/user-trash"));
        QCOMPARE(bin.data(roles.key("location")).toString(), QStringLiteral("trash:///"));
        QCOMPARE(bin.data(roles.key("sourceRow")).toInt(), 4);
        QCOMPARE(bin.data(roles.key("section")).toString(), QStringLiteral("Places")); // omanta's, for its menus
        const QModelIndex ebay = model.index(0, 0);
        QCOMPARE(ebay.data(roles.key("location")).toString(), QDir::homePath() + "/GoogleDrive/eBay Photos");
        QCOMPARE(ebay.data(roles.key("sourceRow")).toInt(), -1);
        QCOMPARE(ebay.data(roles.key("custom")).toBool(), true);
        QCOMPARE(ebay.data(roles.key("mountable")).toBool(), false);
        QCOMPARE(model.sectionInfo("cloud").value("title").toString(), QStringLiteral("Cloud"));
        QCOMPARE(model.sectionInfo("cloud").value("header").toBool(), true);
        QCOMPARE(model.sectionInfo("places").value("header").toBool(), false);
        QCOMPARE(model.rowForLocation(QStringLiteral("trash:///")), 2);

        // Hand edits apply live: emptying the file restores omanta's sidebar.
        QSignalSpy changed(&layout, &SidebarLayout::changed);
        write(path, "");
        QVERIFY(changed.wait(3000));
        QCOMPARE(rows(&model).size(), 9);
        QCOMPARE(rows(&model).first(), QStringLiteral("places:Home"));
    }

    void aMistakeKeepsTheLastGoodSidebar()
    {
        FakePlaces places;
        const QString path = freshPath();
        write(path, "[[entry]]\nmatch = \"trash\"\nhidden = true\n");
        SidebarLayout layout(path, path + ".folded");
        SidebarModel model(&places, &layout);
        QCOMPARE(rows(&model).size(), 8);
        QSignalSpy problem(&layout, &SidebarLayout::problemChanged);
        write(path, "[[entry]]\nmatch = \"trash\"\nhidden = maybe\n");
        QVERIFY(problem.wait(3000));
        QVERIFY(layout.problem().startsWith("sidebar.toml line 3"));
        QCOMPARE(rows(&model).size(), 8);
        write(path, "");
        QTRY_VERIFY(layout.problem().isEmpty());
        QTRY_COMPARE(rows(&model).size(), 9);
    }

    void foldingIsRemembered()
    {
        FakePlaces places;
        const QString path = freshPath();
        write(path, "headers = true\n");
        {
            SidebarLayout layout(path, path + ".folded");
            SidebarModel model(&places, &layout);
            QCOMPARE(model.sectionInfo("bookmarks").value("title").toString(), QStringLiteral("Bookmarks"));
            model.toggleFolded("bookmarks");
            QVERIFY(rows(&model).contains("bookmarks:Work (folded)"));
            QVERIFY(rows(&model).contains("places:Home"));
            QTRY_VERIFY(QFile::exists(path + ".folded"));
        }
        SidebarLayout again(path, path + ".folded");
        SidebarModel model(&places, &again);
        QVERIFY(model.sectionInfo("bookmarks").value("folded").toBool());
        model.toggleFolded("bookmarks");
        QVERIFY(!rows(&model).join(',').contains("folded"));
    }

    // The editor (phase 5 step 3): the file to maps and back, unchanged;
    // odd characters survive.
    void roundTrip()
    {
        const QByteArray text = "headers = true\n[[section]]\nid = \"cloud\"\nname = \"Cloud \\\"stuff\\\"\"\n"
                                "[[section]]\nid = \"devices\"\nhidden = true\n"
                                "[[entry]]\nmatch = \"trash\"\nname = \"Bin\"\nicon = \"user-trash\"\npinned = true\n"
                                "[[entry]]\npath = \"~/Work\"\nsection = \"cloud\"\nhidden = true\n"
                                "[[entry]]\nsearch = \"~/GoogleDrive\"\nname = \"Drive\\\\photos\"\ntype = \"pictures\"\n"
                                "changed = \"week\"\nsubfolders = false\ntext = \"a\\tb\"\n";
        SidebarConfig c;
        QString error;
        QVERIFY2(SidebarConfig::parse(text, &c, &error), qPrintable(error));
        const SidebarConfig back = SidebarConfig::fromMap(c.toMap());
        SidebarConfig reread;
        QVERIFY2(SidebarConfig::parse(back.render(), &reread, &error), qPrintable(error + "\n" + back.render()));
        QCOMPARE(reread.toMap(), c.toMap());
        QCOMPARE(reread.sections.at(0).name, QStringLiteral("Cloud \"stuff\""));
        QCOMPARE(reread.entries.at(2).name, QStringLiteral("Drive\\photos"));
        QCOMPARE(reread.entries.at(2).text, QStringLiteral("a\tb"));
        QVERIFY(!reread.entries.at(2).subfolders);
    }

    // A separator line: written and read back, laid out where it's pinned,
    // and shown by the model as a line (no name, no folder).
    void separators()
    {
        QVERIFY(parseError("[[entry]]\nseparator = true\npath = \"~/x\"\n").contains("one of"));
        QVERIFY(parseError("[[entry]]\nseparator = \"yes\"\n").contains("true or false"));
        FakePlaces places;
        const QString path = freshPath();
        write(path, "[[entry]]\nmatch = \"home\"\npinned = true\n"
                    "[[entry]]\nseparator = true\npinned = true\n"
                    "[[entry]]\nseparator = true\nsection = \"bookmarks\"\n");
        SidebarLayout layout(path, path + ".folded");
        QVERIFY2(layout.problem().isEmpty(), qPrintable(layout.problem()));
        SidebarModel model(&places, &layout);
        QStringList seen = rows(&model);
        QCOMPARE(seen.mid(0, 3), (QStringList { "places:Home", "places:", "places:Recent" }));
        // Unpinned: after the bookmarks, before the devices.
        QCOMPARE(seen.at(seen.indexOf("devices:32 GB Volume") - 1), QStringLiteral("bookmarks:"));
        const int separator = model.roleNames().key("separator");
        QVERIFY(model.index(1, 0).data(separator).toBool());
        QVERIFY(!model.index(0, 0).data(separator).toBool());
        QCOMPARE(model.index(1, 0).data(model.roleNames().key("location")).toString(), QString());

        // Round trip through the editor's maps and the written file.
        const SidebarConfig back = SidebarConfig::fromMap(layout.draft());
        QVERIFY(back.render().contains("separator = true\npinned = true\n"));
        SidebarConfig reread;
        QString error;
        QVERIFY2(SidebarConfig::parse(back.render(), &reread, &error), qPrintable(error));
        QCOMPARE(reread.toMap(), layout.draft());
        // The editor sees it as one.
        const QVariantList arranged = layout.arrange(layout.draft(), &model);
        QCOMPARE(arranged.at(2).toMap().value("type").toString(), QStringLiteral("separator"));
    }

    // What the editor lists: every section (hidden and empty ones too),
    // hidden entries, and entries that match nothing right now.
    void editorArrangement()
    {
        FakePlaces places;
        const QString path = freshPath();
        write(path, "[[section]]\nid = \"cloud\"\nname = \"Cloud\"\n"
                    "[[section]]\nid = \"spare\"\nname = \"Spare\"\n"
                    "[[section]]\nid = \"devices\"\nhidden = true\n"
                    "[[entry]]\nmatch = \"recent\"\nhidden = true\n"
                    "[[entry]]\nmatch = \"USB stick\"\nsection = \"cloud\"\n"
                    "[[entry]]\nsearch = \"~/GoogleDrive\"\nname = \"Week\"\nchanged = \"week\"\nsection = \"cloud\"\n");
        SidebarLayout layout(path, path + ".folded");
        SidebarModel model(&places, &layout);
        const QVariantList rows = layout.arrange(layout.draft(), &model);
        QStringList seen;
        for (const QVariant &v : rows) {
            const QVariantMap m = v.toMap();
            if (m.value("kind") == "section")
                seen << "[" + m.value("id").toString() + (m.value("hidden").toBool() ? " hidden" : "") + "]";
            else
                seen << m.value("name").toString() + (m.value("hidden").toBool() ? " (hidden)" : "")
                            + (m.value("missing").toBool() ? " (missing)" : "");
        }
        QCOMPARE(seen, (QStringList { "[cloud]", "USB stick (missing)", "Week", "[spare]", "[devices hidden]",
                                      "32 GB Volume", "[places]", "Home", "Recent (hidden)", "Starred", "Network",
                                      "Trash", "[bookmarks]", "Downloads", "Work", "GoogleDrive" }));
        // Each place says how to match it, and where it came from.
        for (const QVariant &v : rows) {
            const QVariantMap m = v.toMap();
            if (m.value("name") == "Trash")
                QCOMPARE(m.value("match").toString(), QStringLiteral("trash"));
            if (m.value("name") == "Work") {
                QCOMPARE(m.value("match").toString(), QStringLiteral("~/Work"));
                QCOMPARE(m.value("entry").toInt(), -1);
                QCOMPARE(m.value("defaultSection").toString(), QStringLiteral("bookmarks"));
            }
            if (m.value("name") == "Week") {
                QCOMPARE(m.value("type").toString(), QStringLiteral("search"));
                QCOMPARE(m.value("search").toMap().value("changed").toString(), QStringLiteral("week"));
            }
        }
    }

    // Saving writes the file (old one kept as .bak), and the sidebar follows
    // at once.
    void editorSaves()
    {
        FakePlaces places;
        const QString path = freshPath();
        write(path, "# my notes\n[[entry]]\nmatch = \"recent\"\nhidden = true\n");
        SidebarLayout layout(path, path + ".folded");
        SidebarModel model(&places, &layout);
        QVariantMap draft = layout.draft();
        QVariantList entries = draft.value("entries").toList();
        entries << QVariantMap { { "match", "trash" }, { "name", "Bin" }, { "pinned", true } };
        draft.insert("entries", entries);
        QCOMPARE(layout.save(draft), QString());
        QVERIFY(layout.problem().isEmpty());
        QCOMPARE(rows(&model).first(), QStringLiteral("places:Bin"));
        QVERIFY(!rows(&model).contains("places:Recent"));
        QFile bak(path + ".bak");
        QVERIFY(bak.open(QIODevice::ReadOnly));
        QVERIFY(bak.readAll().startsWith("# my notes"));
        // A draft that can't be written as a valid file is refused, and
        // nothing changes.
        QVariantMap bad = layout.draft();
        bad.insert("entries", QVariantList { QVariantMap { { "name", "nothing to match" } } });
        QVERIFY(layout.save(bad).startsWith("Couldn't save"));
        QCOMPARE(rows(&model).first(), QStringLiteral("places:Bin"));
        // An empty draft is the normal sidebar.
        QCOMPARE(layout.save(QVariantMap()), QString());
        QCOMPARE(rows(&model).first(), QStringLiteral("places:Home"));
    }

    // Reordering bookmarks in omanta's model arrives as a move, so the
    // sidebar keeps the delegate being dragged.
    void sourceMovesStayMoves()
    {
        FakePlaces places;
        const QString path = freshPath();
        write(path, "[[entry]]\nmatch = \"recent\"\nhidden = true\n");
        SidebarLayout layout(path, path + ".folded");
        SidebarModel model(&places, &layout);
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        QSignalSpy moved(&model, &QAbstractItemModel::rowsMoved);
        QSignalSpy removed(&model, &QAbstractItemModel::rowsRemoved);
        QSignalSpy inserted(&model, &QAbstractItemModel::rowsInserted);
        places.move(7, 5); // GoogleDrive before Downloads
        QCOMPARE(moved.size(), 1);
        QCOMPARE(removed.size(), 0);
        QCOMPARE(inserted.size(), 0);
        QCOMPARE(rows(&model).mid(4, 3), (QStringList { "bookmarks:GoogleDrive", "bookmarks:Downloads", "bookmarks:Work" }));
        QCOMPARE(model.index(4, 0).data(model.roleNames().key("sourceRow")).toInt(), 5);

        // A device appearing is an insert; it going, a removal.
        places.add(QStringLiteral("USB"), QStringLiteral("/run/media/usb"), QStringLiteral("Devices"));
        QCOMPARE(inserted.size(), 1);
        QCOMPARE(rows(&model).last(), QStringLiteral("devices:USB"));
        places.removeLast();
        QCOMPARE(removed.size(), 1);
    }
};

QTEST_GUILESS_MAIN(TestSidebarLayout)
#include "tst_sidebarlayout.moc"
