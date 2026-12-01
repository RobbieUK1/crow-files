// crow-files: menus.toml (spec: "Context menus"): parsing, the layouts it
// makes, the conditions, and the commands it would run. Temp files and
// made-up selections only; nothing is run except one harmless `sh`.

#include "MenuLayout.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

using crow::MenuConfig;
using crow::MenuContext;
using crow::MenuLayout;

class TestMenuLayout : public QObject
{
    Q_OBJECT

    QTemporaryDir m_dir;
    int m_n = 0;

    QString freshPath() { return m_dir.filePath(QStringLiteral("menus-%1.toml").arg(++m_n)); }

    static void write(const QString &file, const QByteArray &text)
    {
        QFile f(file);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(text);
    }

    static MenuContext ctx(const QList<std::tuple<QString, bool, QString>> &items, const QString &folder = QStringLiteral("/home/me/Pictures"))
    {
        MenuContext c;
        c.folder = folder;
        for (const auto &[path, isDir, type] : items)
            c.items << MenuContext::Item { path, isDir, type };
        return c;
    }

    // The layout as a compact string: built-ins by id ("label" if renamed),
    // "|" separators, "[Sub: …]" submenus, "!label" commands, "@" actions.
    static QString shape(const QVariantList &list)
    {
        QStringList out;
        for (const QVariant &v : list) {
            const QVariantMap m = v.toMap();
            const QString type = m.value(QStringLiteral("type")).toString();
            if (type == QLatin1String("builtin"))
                out << (m.contains(QStringLiteral("label"))
                            ? m.value(QStringLiteral("id")).toString() + QLatin1Char('=') + m.value(QStringLiteral("label")).toString()
                            : m.value(QStringLiteral("id")).toString());
            else if (type == QLatin1String("separator"))
                out << QStringLiteral("|");
            else if (type == QLatin1String("actions"))
                out << QStringLiteral("@");
            else if (type == QLatin1String("action"))
                out << QStringLiteral("@") + m.value(QStringLiteral("id")).toString();
            else if (type == QLatin1String("command"))
                out << QStringLiteral("!") + m.value(QStringLiteral("label")).toString();
            else if (type == QLatin1String("submenu"))
                out << QStringLiteral("[%1: %2]").arg(m.value(QStringLiteral("label")).toString(),
                                                     shape(m.value(QStringLiteral("children")).toList()));
        }
        return out.join(QLatin1Char(' '));
    }

    QString shapeFor(const QByteArray &toml, const QString &menu, const MenuContext &c)
    {
        const QString file = freshPath();
        write(file, toml);
        MenuLayout layout(file);
        if (!layout.problem().isEmpty())
            return QStringLiteral("PROBLEM ") + layout.problem();
        return shape(layout.layout(menu, c));
    }

    const QString kDefault = QStringLiteral(
        "open open-with preview | open-in-terminal open-in-new-tab bookmark star | cut copy copy-path paste move-to "
        "copy-to create-link | new-folder new-document rename compress extract-here extract-to forget-connection "
        "restore empty-trash trash delete | properties | show-hidden reload | @");

private Q_SLOTS:
    void defaultsAreOmantasOrder()
    {
        const MenuContext one = ctx({ { QStringLiteral("/home/me/Pictures/a.jpg"), false, QStringLiteral("image/jpeg") } });
        QCOMPARE(shapeFor("", QStringLiteral("file"), one), kDefault);
        MenuLayout none(freshPath()); // no file at all
        QCOMPARE(shape(none.layout(QStringLiteral("empty"), ctx({}))), kDefault);
        QVERIFY(none.problem().isEmpty());
    }

    void whichMenu()
    {
        MenuLayout layout(freshPath());
        const auto map = [](const MenuContext &c) {
            QVariantList items;
            for (const auto &i : c.items)
                items << QVariantMap { { QStringLiteral("path"), i.path }, { QStringLiteral("isDir"), i.isDir } };
            return QVariantMap { { QStringLiteral("items"), items } };
        };
        QCOMPARE(layout.menuFor(map(ctx({}))), QStringLiteral("empty"));
        QCOMPARE(layout.menuFor(map(ctx({ { QStringLiteral("/a"), true, {} } }))), QStringLiteral("folder"));
        QCOMPARE(layout.menuFor(map(ctx({ { QStringLiteral("/a"), true, {} }, { QStringLiteral("/b"), false, {} } }))),
                 QStringLiteral("file"));
    }

    void changesHideMoveRename()
    {
        const MenuContext one = ctx({ { QStringLiteral("/home/me/a.txt"), false, QStringLiteral("text/plain") } });
        const QString s = shapeFor("\n"
            "[[menu.file.items]]\n"
            "builtin = \"copy-path\"\n"
            "hidden = true\n"
            "\n"
            "[[menu.file.items]]\n"
            "builtin = \"paste\"\n"
            "after = \"open\"\n"
            "label = \"Paste here\"\n"
            "\n"
            "[[menu.file.items]]\n"
            "builtin = \"properties\"\n"
            "before = \"open\"\n"
            "", QStringLiteral("file"), one);
        QVERIFY2(s.startsWith(QStringLiteral("properties open paste=Paste here open-with preview |")), qPrintable(s));
        QVERIFY2(!s.contains(QStringLiteral("copy-path")), qPrintable(s));
        // The other menus are untouched.
        QCOMPARE(shapeFor("[[menu.file.items]]\nbuiltin = \"cut\"\nhidden = true\n", QStringLiteral("folder"), one), kDefault);
    }

    void fullLayoutKeepsLeftOvers()
    {
        const QString s = shapeFor("\n"
            "[menu.empty]\n"
            "layout = \"full\"\n"
            "items = [ { builtin = \"paste\" }, { builtin = \"new-folder\" }, { separator = true },\n"
            "          { builtin = \"reload\" }, { builtin = \"cut\", hidden = true } ]\n"
            "", QStringLiteral("empty"), ctx({}));
        // Listed first, in order; the rest after a separator, in omanta's
        // order; "cut" is hidden, not left over.
        QVERIFY2(s.startsWith(QStringLiteral("paste new-folder | reload | open open-with preview open-in-terminal")), qPrintable(s));
        QVERIFY2(!s.contains(QStringLiteral(" cut ")), qPrintable(s));
        QVERIFY2(s.endsWith(QStringLiteral("show-hidden @")), qPrintable(s));
    }

    void submenusTakeTheirItems()
    {
        const QString s = shapeFor("\n"
            "[[menu.file.items]]\n"
            "submenu = \"Send to\"\n"
            "after = \"copy-to\"\n"
            "items = [ { builtin = \"move-to\" }, { builtin = \"copy-to\" }, { action = \"localsend\" } ]\n"
            "", QStringLiteral("file"), ctx({ { QStringLiteral("/x/a"), false, QStringLiteral("text/plain") } }));
        QVERIFY2(s.contains(QStringLiteral("paste [Send to: move-to copy-to @localsend] create-link")), qPrintable(s));
        // An empty submenu isn't shown.
        const QString empty = shapeFor("\n"
            "[[menu.file.items]]\n"
            "submenu = \"Nothing\"\n"
            "items = [ { builtin = \"cut\", hidden = true } ]\n"
            "", QStringLiteral("file"), ctx({ { QStringLiteral("/x/a"), false, QStringLiteral("text/plain") } }));
        QVERIFY2(!empty.contains(QStringLiteral("Nothing")) && !empty.contains(QStringLiteral(" cut ")), qPrintable(empty));
    }

    void conditions()
    {
        const QByteArray toml = "\n"
            "[[menu.file.items]]\n"
            "label = \"PDF only\"\n"
            "command = \"true\"\n"
            "when = { mime = [\"application/pdf\"] }\n"
            "\n"
            "[[menu.file.items]]\n"
            "label = \"One photo\"\n"
            "command = \"true\"\n"
            "when = { extension = [\"jpg\", \".JPEG\"], selection = \"one\" }\n"
            "\n"
            "[[menu.file.items]]\n"
            "label = \"In invoices\"\n"
            "command = \"true\"\n"
            "when = { path = \"~/Invoices/**\" }\n"
            "\n"
            "[[menu.file.items]]\n"
            "label = \"Two or more\"\n"
            "command = \"true\"\n"
            "when = { selection = \">=2\" }\n"
            "\n"
            "[[menu.file.items]]\n"
            "label = \"Needs a missing program\"\n"
            "command = \"true\"\n"
            "when = { requires = [\"crow-no-such-program-xyz\"] }\n"
            "\n"
            "[[menu.folder.items]]\n"
            "label = \"Folders only\"\n"
            "command = \"true\"\n"
            "when = { kind = \"folder\" }\n"
            "";
        const QString home = QDir::homePath();
        const auto file = [&](const MenuContext &c) { return shapeFor(toml, QStringLiteral("file"), c); };
        const MenuContext pdf = ctx({ { QStringLiteral("/a/b.pdf"), false, QStringLiteral("application/pdf") } });
        QVERIFY(file(pdf).contains(QStringLiteral("!PDF only")));
        QVERIFY(!file(pdf).contains(QStringLiteral("!One photo")));
        QVERIFY(!file(pdf).contains(QStringLiteral("Needs a missing program")));
        const MenuContext photo = ctx({ { QStringLiteral("/a/IMG.JPG"), false, QStringLiteral("image/jpeg") } });
        QVERIFY(file(photo).contains(QStringLiteral("!One photo")));
        QVERIFY(!file(photo).contains(QStringLiteral("!PDF only")));
        QVERIFY(!file(photo).contains(QStringLiteral("!Two or more")));
        // "one" counts the matching items: one photo and a PDF still counts as one.
        const MenuContext mixed = ctx({ { QStringLiteral("/a/IMG.jpg"), false, QStringLiteral("image/jpeg") },
                                        { QStringLiteral("/a/b.pdf"), false, QStringLiteral("application/pdf") } });
        QVERIFY(file(mixed).contains(QStringLiteral("!One photo")));
        QVERIFY(file(mixed).contains(QStringLiteral("!Two or more")));
        const MenuContext invoice = ctx({ { home + QStringLiteral("/Invoices/2026/x.pdf"), false, QStringLiteral("application/pdf") } });
        QVERIFY(file(invoice).contains(QStringLiteral("!In invoices")));
        QVERIFY(!file(pdf).contains(QStringLiteral("!In invoices")));
        QVERIFY(shapeFor(toml, QStringLiteral("folder"), ctx({ { QStringLiteral("/a/dir"), true, {} } }))
                    .contains(QStringLiteral("!Folders only")));
        // Hidden built-ins with conditions: shown only when they match.
        const QByteArray onlyPdf = "[[menu.file.items]]\nbuiltin = \"preview\"\nwhen = { mime = \"application/pdf\" }\n";
        QVERIFY(shapeFor(onlyPdf, QStringLiteral("file"), pdf).contains(QStringLiteral(" preview ")));
        QVERIFY(!shapeFor(onlyPdf, QStringLiteral("file"), photo).contains(QStringLiteral(" preview ")));
    }

    void locations()
    {
        const QString file = freshPath();
        write(file, "\n"
            "[[menu.file.items]]\n"
            "label = \"Drive only\"\n"
            "command = \"true\"\n"
            "when = { location = \"drive\" }\n"
            "");
        MenuLayout layout(file);
        const QByteArray mounts =
            "36 25 0:32 / /home/me/GoogleDrive rw,nosuid - fuse.rclone gdrive: rw\n"
            "30 1 259:2 / / rw - ext4 /dev/root rw\n";
        layout.setDetectorForTesting(crow::LocationDetector::fromText(mounts, "[gdrive]\ntype = drive\n"));
        QVERIFY(shape(layout.layout(QStringLiteral("file"),
                                    ctx({ { QStringLiteral("/home/me/GoogleDrive/a.jpg"), false, QStringLiteral("image/jpeg") } })))
                    .contains(QStringLiteral("!Drive only")));
        QVERIFY(!shape(layout.layout(QStringLiteral("file"),
                                     ctx({ { QStringLiteral("/home/me/a.jpg"), false, QStringLiteral("image/jpeg") } })))
                     .contains(QStringLiteral("!Drive only")));
    }

    void commandsAndPlaceholders()
    {
        const QString file = freshPath();
        write(file, "\n"
            "[[menu.file.items]]\n"
            "label = \"Photos\"\n"
            "command = \"echo --files %f --names %n --in %d --tag=x%%y\"\n"
            "when = { extension = \"jpg\" }\n"
            "\n"
            "[[menu.file.items]]\n"
            "label = \"Each\"\n"
            "command = \"echo one %f\"\n"
            "each = true\n"
            "\n"
            "[[menu.file.items]]\n"
            "label = \"Missing\"\n"
            "command = \"crow-no-such-program-xyz %f\"\n"
            "");
        MenuLayout layout(file);
        const MenuContext c = ctx({ { QStringLiteral("/p/a b.jpg"), false, QStringLiteral("image/jpeg") },
                                    { QStringLiteral("/p/c.txt"), false, QStringLiteral("text/plain") },
                                    { QStringLiteral("/p/d.jpg"), false, QStringLiteral("image/jpeg") } },
                                  QStringLiteral("/p"));
        const QVariantList list = layout.layout(QStringLiteral("file"), c);
        QString photos, each, missing;
        int photoCount = 0;
        for (const QVariant &v : list) {
            const QVariantMap m = v.toMap();
            if (m.value(QStringLiteral("label")) == QLatin1String("Photos")) {
                photos = m.value(QStringLiteral("key")).toString();
                photoCount = m.value(QStringLiteral("count")).toInt();
            } else if (m.value(QStringLiteral("label")) == QLatin1String("Each")) {
                each = m.value(QStringLiteral("key")).toString();
            } else if (m.value(QStringLiteral("label")) == QLatin1String("Missing")) {
                missing = m.value(QStringLiteral("key")).toString();
            }
        }
        QCOMPARE(photoCount, 2); // the filtered selection: the two .jpg files
        const QList<QStringList> runs = layout.invocations(photos, c);
        QCOMPARE(runs.size(), 1);
        const QStringList argv = runs.first();
        QVERIFY(argv.first().endsWith(QStringLiteral("/echo")));
        QCOMPARE(argv.mid(1), (QStringList { QStringLiteral("--files"), QStringLiteral("/p/a b.jpg"), QStringLiteral("/p/d.jpg"),
                                             QStringLiteral("--names"), QStringLiteral("a b.jpg"), QStringLiteral("d.jpg"),
                                             QStringLiteral("--in"), QStringLiteral("/p"), QStringLiteral("--tag=x%y") }));
        QCOMPARE(layout.invocations(each, c).size(), 3);
        QVERIFY(layout.invocations(missing, c).isEmpty());
        QVERIFY(layout.run(missing, c).contains(QStringLiteral("isn't installed")));
    }

    void shellStyleQuoting()
    {
        // TOML literal strings ('''…''') keep the command exactly as typed:
        //   echo 'a b' "c \"d\"" e\ f %n
        const QByteArray quoted = "[[menu.file.items]]\n"
                                  "label = \"Quoted\"\n"
                                  "command = '''echo 'a b' \"c \\\"d\\\"\" e\\ f %n'''\n";
        const QString file = freshPath();
        write(file, quoted + "\n[[menu.file.items]]\nlabel = \"Unclosed\"\ncommand = \"echo 'oops\"\n");
        MenuLayout broken(file);
        QVERIFY2(broken.problem().contains(QStringLiteral("quote")), qPrintable(broken.problem()));

        write(file, quoted);
        MenuLayout layout(file);
        QVERIFY2(layout.problem().isEmpty(), qPrintable(layout.problem()));
        const MenuContext c = ctx({ { QStringLiteral("/p/it's.txt"), false, QStringLiteral("text/plain") } });
        QString key;
        for (const QVariant &v : layout.layout(QStringLiteral("file"), c))
            if (v.toMap().value(QStringLiteral("label")) == QLatin1String("Quoted"))
                key = v.toMap().value(QStringLiteral("key")).toString();
        const QList<QStringList> runs = layout.invocations(key, c);
        QCOMPARE(runs.size(), 1);
        QCOMPARE(runs.first().mid(1), (QStringList { QStringLiteral("a b"), QStringLiteral("c \"d\""), QStringLiteral("e f"),
                                                     QStringLiteral("it's.txt") }));
    }

    void refreshRunsAndReports()
    {
        const QString out = m_dir.filePath(QStringLiteral("ran.txt"));
        const QString file = freshPath();
        write(file, QStringLiteral("\n"
            "[[menu.file.items]]\n"
            "label = \"Write names\"\n"
            "command = \"sh -c 'printf %%s \\\"$*\\\" > %1' sh %n\"\n"
            "refresh = true\n"
            "").arg(out).toUtf8());
        MenuLayout layout(file);
        QVERIFY2(layout.problem().isEmpty(), qPrintable(layout.problem()));
        const MenuContext c = ctx({ { QStringLiteral("/p/x.txt"), false, QStringLiteral("text/plain") } }, m_dir.path());
        QString key;
        for (const QVariant &v : layout.layout(QStringLiteral("file"), c))
            if (v.toMap().value(QStringLiteral("label")) == QLatin1String("Write names"))
                key = v.toMap().value(QStringLiteral("key")).toString();
        QVERIFY(!key.isEmpty());
        QSignalSpy finished(&layout, &MenuLayout::commandFinished);
        QCOMPARE(layout.run(key, c), QString());
        QVERIFY(finished.wait(5000));
        QCOMPARE(finished.first().at(0).toString(), m_dir.path());
        QVERIFY(finished.first().at(1).toBool());
        QFile f(out);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QCOMPARE(f.readAll(), QByteArray("x.txt"));
    }

    void mistakesKeepTheLastGoodMenus()
    {
        const QString file = freshPath();
        write(file, "[[menu.file.items]]\nbuiltin = \"cut\"\nhidden = true\n");
        MenuLayout layout(file);
        const MenuContext one = ctx({ { QStringLiteral("/a"), false, QStringLiteral("text/plain") } });
        QVERIFY(!shape(layout.layout(QStringLiteral("file"), one)).contains(QStringLiteral(" cut ")));

        const QList<std::pair<QByteArray, QString>> bad = {
            { "[[menu.file.items]]\nbuiltin = \"cutt\"\n", QStringLiteral("line 2") },
            { "[[menu.file.items]]\n\nlabel = \"x\"\n", QStringLiteral("exactly one of") },
            { "[[menu.side.items]]\nseparator = true\n", QStringLiteral("no \"side\" menu") },
            { "[[menu.sidebar.items]]\nbuiltin = \"cut\"\n", QStringLiteral("remove-bookmark") },
            { "[[menu.tab.items]]\nactions = true\n", QStringLiteral("action files only") },
            { "[[menu.sidebar.items]]\nlabel = \"x\"\ncommand = \"ls\"\nwhen = { section = \"cloud\" }\n", QStringLiteral("section") },
            { "[[menu.file.items]]\ncommand = \"ls\"\n", QStringLiteral("label") },
            { "[[menu.file.items]]\nlabel = \"x\"\ncommand = \"ls\"\nwhen = { selection = \"lots\" }\n", QStringLiteral("selection") },
            { "[[menu.file.items]]\nlabel = \"x\"\ncommand = \"ls\"\nwhen = { location = \"cloud\" }\n", QStringLiteral("location") },
            { "[menu.file]\nlayout = \"all\"\n", QStringLiteral("layout") },
            { "[[menu.file.items]\n", QStringLiteral("line 1") },
        };
        for (const auto &[text, expected] : bad) {
            write(file, text);
            QTRY_VERIFY2(!layout.problem().isEmpty(), text.constData());
            QVERIFY2(layout.problem().contains(expected), qPrintable(layout.problem()));
            // Still the last good menus.
            QVERIFY(!shape(layout.layout(QStringLiteral("file"), one)).contains(QStringLiteral(" cut ")));
            write(file, "[[menu.file.items]]\nbuiltin = \"cut\"\nhidden = true\n");
            QTRY_VERIFY(layout.problem().isEmpty());
        }
        // Removing the line brings the item straight back.
        write(file, "");
        QTRY_VERIFY(shape(layout.layout(QStringLiteral("file"), one)).contains(QStringLiteral(" cut ")));
    }

    // Phase 4 step 2: the sidebar and tab menus. The one "selected" item is
    // the entry's or tab's folder; section limits a sidebar item.
    void sidebarAndTabMenus()
    {
        const MenuContext none;
        QCOMPARE(shapeFor("", QStringLiteral("sidebar"), none),
                 QStringLiteral("open-in-new-tab reorder-bookmarks remove-bookmark empty-trash"));
        QCOMPARE(shapeFor("", QStringLiteral("tab"), none),
                 QStringLiteral("new-tab | reload copy-location | close-other-tabs close-tabs-to-right close-tab"));

        const QString file = freshPath();
        write(file, "[[menu.sidebar.items]]\n"
                    "builtin = \"remove-bookmark\"\n"
                    "before = \"open-in-new-tab\"\n"
                    "label = \"Unbookmark\"\n"
                    "\n"
                    "[[menu.sidebar.items]]\n"
                    "label = \"Bookmarked\"\n"
                    "command = \"echo %f in %d\"\n"
                    "when = { section = \"bookmarks\" }\n"
                    "\n"
                    "[[menu.tab.items]]\n"
                    "builtin = \"close-tab\"\n"
                    "after = \"new-tab\"\n"
                    "\n"
                    "[[menu.tab.items]]\n"
                    "builtin = \"copy-location\"\n"
                    "hidden = true\n");
        MenuLayout layout(file);
        QVERIFY2(layout.problem().isEmpty(), qPrintable(layout.problem()));
        MenuContext bookmark = ctx({ { QStringLiteral("/home/me/Work"), true, QStringLiteral("inode/directory") } },
                                   QStringLiteral("/home/me/Work"));
        bookmark.section = QStringLiteral("Bookmarks");
        QCOMPARE(shape(layout.layout(QStringLiteral("sidebar"), bookmark)),
                 QStringLiteral("remove-bookmark=Unbookmark open-in-new-tab reorder-bookmarks empty-trash !Bookmarked"));
        MenuContext place = bookmark;
        place.section = QStringLiteral("Places");
        QVERIFY(!shape(layout.layout(QStringLiteral("sidebar"), place)).contains(QStringLiteral("Bookmarked")));
        // The command gets the entry's folder for %f and %d.
        QString key;
        for (const QVariant &v : layout.layout(QStringLiteral("sidebar"), bookmark))
            if (v.toMap().value(QStringLiteral("label")) == QLatin1String("Bookmarked"))
                key = v.toMap().value(QStringLiteral("key")).toString();
        const QList<QStringList> runs = layout.invocations(key, bookmark);
        QCOMPARE(runs.size(), 1);
        QCOMPARE(runs.first().mid(1), (QStringList { QStringLiteral("/home/me/Work"), QStringLiteral("in"),
                                                     QStringLiteral("/home/me/Work") }));
        QCOMPARE(shape(layout.layout(QStringLiteral("tab"), bookmark)),
                 QStringLiteral("new-tab close-tab | reload | close-other-tabs close-tabs-to-right"));
    }

    void templateParses()
    {
        MenuConfig config;
        QString error;
        QVERIFY2(MenuConfig::parse(MenuConfig::templateText(), &config, &error), qPrintable(error));
        QVERIFY(config.menus.isEmpty()); // all examples are commented out
    }
};

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    TestMenuLayout test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_menulayout.moc"
