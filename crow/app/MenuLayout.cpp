#include "MenuLayout.h"

#include "GithubFeature.h"

#include "CrowPaths.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QThreadPool>

#include <toml++/toml.hpp>

Q_LOGGING_CATEGORY(lcMenus, "crow.menus")

namespace crow {

namespace {

struct ConfigError
{
    QString message;
};

[[noreturn]] void fail(const toml::node *node, const QString &message)
{
    if (node && node->source().begin.line > 0)
        throw ConfigError { QStringLiteral("line %1: %2").arg(node->source().begin.line).arg(message) };
    throw ConfigError { message };
}

QString str(std::string_view s)
{
    return QString::fromUtf8(s.data(), qsizetype(s.size()));
}

void rejectUnknownKeys(const toml::table &table, std::initializer_list<std::string_view> known, const QString &where)
{
    for (const auto &[key, node] : table)
        if (std::find(known.begin(), known.end(), key.str()) == known.end())
            fail(&node, QStringLiteral("unknown setting \"%1\"%2").arg(str(key.str()), where));
}

QString getString(const toml::table &t, const char *key)
{
    const toml::node *node = t.get(key);
    if (!node)
        return {};
    const auto v = node->value_exact<std::string>();
    if (!v)
        fail(node, QStringLiteral("\"%1\" should be text in quotes").arg(QLatin1String(key)));
    return QString::fromStdString(*v);
}

bool getBool(const toml::table &t, const char *key)
{
    const toml::node *node = t.get(key);
    if (!node)
        return false;
    const auto v = node->value_exact<bool>();
    if (!v)
        fail(node, QStringLiteral("\"%1\" should be true or false").arg(QLatin1String(key)));
    return *v;
}

// A text or a list of texts.
QStringList getList(const toml::table &t, const char *key)
{
    const toml::node *node = t.get(key);
    if (!node)
        return {};
    if (auto v = node->value_exact<std::string>())
        return { QString::fromStdString(*v) };
    const toml::array *array = node->as_array();
    if (!array)
        fail(node, QStringLiteral("\"%1\" should be text, or a list like [\"a\", \"b\"]").arg(QLatin1String(key)));
    QStringList out;
    for (const toml::node &item : *array) {
        const auto v = item.value_exact<std::string>();
        if (!v)
            fail(&item, QStringLiteral("each entry in \"%1\" should be text in quotes").arg(QLatin1String(key)));
        out << QString::fromStdString(*v);
    }
    return out;
}

bool validSelection(const QString &s)
{
    static const QRegularExpression re(QStringLiteral("^(none|one|many|any|\\d+|>=\\d+|<=\\d+|>\\d+|<\\d+)$"));
    return re.match(s).hasMatch();
}

MenuWhen parseWhen(const toml::node *node)
{
    const toml::table *t = node->as_table();
    if (!t)
        fail(node, QStringLiteral("\"when\" should look like when = { mime = [\"image/*\"], selection = \"one\" }"));
    rejectUnknownKeys(*t,
                      { "mime", "extension", "extensions", "path", "paths", "location", "selection", "kind", "requires",
                        "section" },
                      QStringLiteral(" in \"when\""));
    MenuWhen w;
    w.mime = getList(*t, "mime");
    w.extensions = getList(*t, "extension") + getList(*t, "extensions");
    w.paths = getList(*t, "path") + getList(*t, "paths");
    w.locations = getList(*t, "location");
    for (const QString &l : std::as_const(w.locations))
        if (l != QLatin1String("local") && l != QLatin1String("nas") && l != QLatin1String("drive"))
            fail(t->get("location"), QStringLiteral("location should be \"local\", \"nas\" or \"drive\""));
    w.selection = getString(*t, "selection").trimmed();
    if (!w.selection.isEmpty() && !validSelection(w.selection))
        fail(t->get("selection"),
             QStringLiteral("selection should be \"none\", \"one\", \"many\", \"any\", a number, or like \">=2\""));
    w.kind = getString(*t, "kind");
    if (!w.kind.isEmpty() && w.kind != QLatin1String("file") && w.kind != QLatin1String("folder")
        && w.kind != QLatin1String("any"))
        fail(t->get("kind"), QStringLiteral("kind should be \"file\", \"folder\" or \"any\""));
    w.programs = getList(*t, "requires");
    // crow-files: the sidebar's sections (spec: "Context menus", phase 4 step 2).
    w.sections = getList(*t, "section");
    for (const QString &s : std::as_const(w.sections))
        if (!MenuConfig::sidebarSections().contains(s, Qt::CaseInsensitive))
            fail(t->get("section"), QStringLiteral("section should be one of: %1")
                                        .arg(MenuConfig::sidebarSections().join(QStringLiteral(", ")).toLower()));
    return w;
}

QStringList splitWords(const QString &command, bool *ok);

MenuEntry parseEntry(const QString &menu, const toml::node &node, int depth)
{
    const toml::table *t = node.as_table();
    if (!t)
        fail(&node, QStringLiteral("each menu entry should be a [[menu.%1.items]] section or { … }").arg(menu));
    MenuEntry e;
    e.line = int(node.source().begin.line);
    int kinds = 0;
    for (const char *k : { "builtin", "separator", "submenu", "command", "action", "actions" })
        if (t->contains(k))
            ++kinds;
    if (kinds != 1)
        fail(&node, QStringLiteral("each entry needs exactly one of: builtin, separator, submenu, command, action, actions"));

    if ((t->contains("action") || t->contains("actions")) && !MenuConfig::defaultOrder(menu).contains(QStringLiteral("actions")))
        fail(&node, QStringLiteral("omanta's action files only go in the file, folder and empty menus"));

    if (t->contains("builtin")) {
        rejectUnknownKeys(*t, { "builtin", "label", "icon", "hidden", "when", "before", "after" }, QString());
        e.type = MenuEntry::Builtin;
        e.id = getString(*t, "builtin");
        if (!MenuConfig::isBuiltin(menu, e.id))
            fail(t->get("builtin"),
                 QStringLiteral("\"%1\" isn't one of this menu's items (they are: %2)")
                     .arg(e.id, MenuConfig::defaultOrder(menu)
                                    .filter(QRegularExpression(QStringLiteral("^(?!actions$)[a-z]")))
                                    .join(QStringLiteral(", "))));
    } else if (t->contains("separator")) {
        rejectUnknownKeys(*t, { "separator", "before", "after" }, QString());
        e.type = MenuEntry::Separator;
    } else if (t->contains("actions")) {
        rejectUnknownKeys(*t, { "actions", "before", "after" }, QString());
        e.type = MenuEntry::Actions;
    } else if (t->contains("action")) {
        rejectUnknownKeys(*t, { "action", "hidden", "when", "before", "after" }, QString());
        e.type = MenuEntry::Action;
        e.id = getString(*t, "action");
    } else if (t->contains("submenu")) {
        rejectUnknownKeys(*t, { "submenu", "id", "icon", "hidden", "when", "items", "before", "after" }, QString());
        e.type = MenuEntry::Submenu;
        e.label = getString(*t, "submenu");
        if (e.label.trimmed().isEmpty())
            fail(t->get("submenu"), QStringLiteral("a submenu needs a name: submenu = \"Send to\""));
        if (depth >= 3)
            fail(&node, QStringLiteral("submenus can go three deep at most"));
        const toml::node *items = t->get("items");
        const toml::array *array = items ? items->as_array() : nullptr;
        if (!array)
            fail(items ? items : &node, QStringLiteral("a submenu needs items = [ … ]"));
        for (const toml::node &child : *array) {
            MenuEntry c = parseEntry(menu, child, depth + 1);
            if (c.type == MenuEntry::Actions)
                fail(&child, QStringLiteral("\"actions = true\" belongs in the menu itself, not a submenu"));
            e.children << c;
        }
    } else {
        rejectUnknownKeys(*t,
                          { "command", "id", "label", "icon", "hidden", "when", "terminal", "confirm", "refresh", "each",
                            "before", "after" },
                          QString());
        e.type = MenuEntry::Command;
        e.command = getString(*t, "command").trimmed();
        if (e.command.isEmpty())
            fail(t->get("command"), QStringLiteral("command is empty"));
        bool quotesOk = false;
        splitWords(e.command, &quotesOk);
        if (!quotesOk)
            fail(t->get("command"), QStringLiteral("a quote in the command isn't closed"));
        e.label = getString(*t, "label");
        if (e.label.trimmed().isEmpty())
            fail(&node, QStringLiteral("a command needs a label = \"…\" to show in the menu"));
        e.terminal = getBool(*t, "terminal");
        e.confirm = getBool(*t, "confirm");
        e.refresh = getBool(*t, "refresh");
        e.each = getBool(*t, "each");
    }
    if (t->contains("id"))
        e.id = getString(*t, "id");
    if (t->contains("label") && e.type == MenuEntry::Builtin)
        e.label = getString(*t, "label");
    e.icon = getString(*t, "icon");
    e.hidden = getBool(*t, "hidden");
    if (const toml::node *w = t->get("when"))
        e.when = parseWhen(w);
    e.before = getString(*t, "before");
    e.after = getString(*t, "after");
    if (!e.before.isEmpty() && !e.after.isEmpty())
        fail(&node, QStringLiteral("use before or after, not both"));
    if (t->contains("actions") && !getBool(*t, "actions"))
        fail(t->get("actions"), QStringLiteral("write actions = true (it marks where omanta's action files go)"));
    return e;
}

// "~/Pictures/**" → a regular expression over whole paths.
QRegularExpression pathGlob(const QString &glob)
{
    const QString expanded = expandHome(glob);
    QString re;
    for (int i = 0; i < expanded.size(); ++i) {
        const QChar c = expanded.at(i);
        if (c == QLatin1Char('*') && i + 1 < expanded.size() && expanded.at(i + 1) == QLatin1Char('*')) {
            re += QStringLiteral(".*");
            ++i;
        } else if (c == QLatin1Char('*')) {
            re += QStringLiteral("[^/]*");
        } else if (c == QLatin1Char('?')) {
            re += QStringLiteral("[^/]");
        } else {
            re += QRegularExpression::escape(QString(c));
        }
    }
    return QRegularExpression(QStringLiteral("^") + re + QStringLiteral("$"));
}

bool countMatches(const QString &selection, int n)
{
    if (selection.isEmpty())
        return true;
    if (selection == QLatin1String("none"))
        return n == 0;
    if (selection == QLatin1String("one"))
        return n == 1;
    if (selection == QLatin1String("many"))
        return n >= 2;
    if (selection == QLatin1String("any"))
        return n >= 1;
    if (selection.startsWith(QLatin1String(">=")))
        return n >= selection.mid(2).toInt();
    if (selection.startsWith(QLatin1String("<=")))
        return n <= selection.mid(2).toInt();
    if (selection.startsWith(QLatin1Char('>')))
        return n > selection.mid(1).toInt();
    if (selection.startsWith(QLatin1Char('<')))
        return n < selection.mid(1).toInt();
    return n == selection.toInt();
}

// The command split into words the way a shell would: 'single quotes',
// "double quotes" (with \" and \\ inside), and \ outside quotes. No
// variables, globs or pipes: for those, run `sh -c '…'`.
QStringList splitWords(const QString &command, bool *ok)
{
    QStringList words;
    QString word;
    bool inWord = false;
    enum { Plain, Single, Double } state = Plain;
    for (qsizetype i = 0; i < command.size(); ++i) {
        const QChar ch = command.at(i);
        if (state == Single) {
            if (ch == QLatin1Char('\''))
                state = Plain;
            else
                word += ch;
        } else if (state == Double) {
            if (ch == QLatin1Char('"'))
                state = Plain;
            else if (ch == QLatin1Char('\\') && i + 1 < command.size()
                     && (command.at(i + 1) == QLatin1Char('"') || command.at(i + 1) == QLatin1Char('\\')))
                word += command.at(++i);
            else
                word += ch;
        } else if (ch.isSpace()) {
            if (inWord)
                words << word;
            word.clear();
            inWord = false;
        } else {
            inWord = true;
            if (ch == QLatin1Char('\''))
                state = Single;
            else if (ch == QLatin1Char('"'))
                state = Double;
            else if (ch == QLatin1Char('\\') && i + 1 < command.size())
                word += command.at(++i);
            else
                word += ch;
        }
    }
    if (inWord)
        words << word;
    *ok = state == Plain;
    return words;
}

QString shellQuote(const QString &value)
{
    QString quoted = value;
    quoted.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
    return QLatin1Char('\'') + quoted + QLatin1Char('\'');
}

QString resolveProgram(const QString &name)
{
    if (name.isEmpty())
        return {};
    const QString expanded = expandHome(name);
    if (expanded.contains(QLatin1Char('/')))
        return QFileInfo(expanded).isExecutable() ? expanded : QString();
    return QStandardPaths::findExecutable(name);
}

} // namespace

const QStringList &MenuConfig::menuNames()
{
    static const QStringList names = { QStringLiteral("file"),  QStringLiteral("folder"), QStringLiteral("empty"),
                                       QStringLiteral("sidebar"), QStringLiteral("tab") };
    return names;
}

const QStringList &MenuConfig::sidebarSections()
{
    static const QStringList sections = { QStringLiteral("Places"), QStringLiteral("Bookmarks"),
                                          QStringLiteral("Devices"), QStringLiteral("Network") };
    return sections;
}

QStringList MenuConfig::defaultOrder(const QString &menu)
{
    if (!menuNames().contains(menu))
        return {};
    // omanta's sidebar row menu (qml/Sidebar.qml, rowMenu).
    if (menu == QLatin1String("sidebar"))
        return { QStringLiteral("open-in-new-tab"), QStringLiteral("reorder-bookmarks"),
                 QStringLiteral("remove-bookmark"), QStringLiteral("empty-trash") };
    // The tab strip's menu (omanta has none; qml/Main.qml, tabMenu).
    if (menu == QLatin1String("tab"))
        return { QStringLiteral("new-tab"),         QStringLiteral("|"),
                 QStringLiteral("reload"),          QStringLiteral("copy-location"),       QStringLiteral("|"),
                 QStringLiteral("close-other-tabs"), QStringLiteral("close-tabs-to-right"), QStringLiteral("close-tab") };
    // omanta's context menu, top to bottom (qml/Main.qml, contextMenu).
    return { QStringLiteral("open"),          QStringLiteral("open-with"),      QStringLiteral("preview"),
             QStringLiteral("|"),             QStringLiteral("open-in-terminal"), QStringLiteral("open-in-new-tab"),
             QStringLiteral("bookmark"),      QStringLiteral("star"),           QStringLiteral("|"),
             QStringLiteral("cut"),           QStringLiteral("copy"),           QStringLiteral("copy-path"),
             QStringLiteral("paste"),         QStringLiteral("move-to"),        QStringLiteral("copy-to"),
             QStringLiteral("create-link"),   QStringLiteral("|"),              QStringLiteral("new-folder"),
             QStringLiteral("new-document"),  QStringLiteral("rename"),         QStringLiteral("compress"),
             QStringLiteral("extract-here"),  QStringLiteral("extract-to"),     QStringLiteral("forget-connection"),
             QStringLiteral("restore"),       QStringLiteral("empty-trash"),    QStringLiteral("trash"),
             QStringLiteral("delete"),        QStringLiteral("|"),              QStringLiteral("properties"),
             QStringLiteral("|"),             QStringLiteral("show-hidden"),    QStringLiteral("reload"),
             QStringLiteral("|"),             QStringLiteral("actions") };
}

bool MenuConfig::isBuiltin(const QString &menu, const QString &id)
{
    return id != QLatin1String("|") && id != QLatin1String("actions") && defaultOrder(menu).contains(id);
}

bool MenuConfig::parse(const QByteArray &text, MenuConfig *out, QString *error)
{
    MenuConfig config;
    try {
        const toml::table root = toml::parse(std::string_view(text.constData(), size_t(text.size())));
        rejectUnknownKeys(root, { "menu" }, QString());
        if (const toml::node *node = root.get("menu")) {
            const toml::table *menus = node->as_table();
            if (!menus)
                fail(node, QStringLiteral("menus are written as [menu.file], [menu.folder], [menu.empty], [menu.sidebar], [menu.tab]"));
            for (const auto &[key, mnode] : *menus) {
                const QString name = str(key.str());
                if (!menuNames().contains(name))
                    fail(&mnode, QStringLiteral("there's no \"%1\" menu (the menus are: %2)")
                                     .arg(name, menuNames().join(QStringLiteral(", "))));
                const toml::table *m = mnode.as_table();
                if (!m)
                    fail(&mnode, QStringLiteral("[menu.%1] should be a section").arg(name));
                rejectUnknownKeys(*m, { "layout", "items" }, QStringLiteral(" in [menu.%1]").arg(name));
                MenuSpec spec;
                const QString layout = getString(*m, "layout");
                if (!layout.isEmpty() && layout != QLatin1String("changes") && layout != QLatin1String("full"))
                    fail(m->get("layout"), QStringLiteral("layout should be \"changes\" or \"full\""));
                spec.full = layout == QLatin1String("full");
                if (const toml::node *items = m->get("items")) {
                    const toml::array *array = items->as_array();
                    if (!array)
                        fail(items, QStringLiteral("items are written as [[menu.%1.items]] sections").arg(name));
                    for (const toml::node &item : *array)
                        spec.entries << parseEntry(name, item, 0);
                }
                config.menus.insert(name, spec);
            }
        }
    } catch (const toml::parse_error &e) {
        const auto line = e.source().begin.line;
        const QString what = str(e.description());
        *error = line > 0 ? QStringLiteral("line %1: %2").arg(line).arg(what) : what;
        return false;
    } catch (const ConfigError &e) {
        *error = e.message;
        return false;
    }
    *out = config;
    return true;
}

QByteArray MenuConfig::referenceText()
{
    return QByteArrayLiteral(
        "# Crow Files menus. Changes here apply the next time a menu opens; a\n"
        "# mistake keeps the last good menus and the window says which line.\n"
        "#\n"
        "# Menus: [menu.file] (files selected), [menu.folder] (only folders\n"
        "# selected), [menu.empty] (right-click on empty space), [menu.sidebar]\n"
        "# (right-click a sidebar entry) and [menu.tab] (right-click a tab).\n"
        "#\n"
        "# Built-in items: open, open-with, preview, open-in-terminal,\n"
        "# open-in-new-tab, bookmark, star, cut, copy, copy-path, paste, move-to,\n"
        "# copy-to, create-link, new-folder, new-document, rename, compress,\n"
        "# extract-here, extract-to, forget-connection, restore, empty-trash,\n"
        "# trash, delete, properties, show-hidden, reload.\n"
        "# Sidebar: open-in-new-tab, reorder-bookmarks, remove-bookmark, empty-trash.\n"
        "# Tab: new-tab, reload, copy-location, close-other-tabs,\n"
        "# close-tabs-to-right, close-tab.\n"
        "# In the sidebar and tab menus, %f and %d are the entry's or tab's folder,\n"
        "# and when = { section = \"bookmarks\" } (places/bookmarks/devices/network)\n"
        "# limits an item to one part of the sidebar.\n"
        "#\n");
}

QByteArray MenuConfig::templateText()
{
    return referenceText() + QByteArrayLiteral(
        "# Examples (remove the # to use one):\n"
        "#\n"
        "# [[menu.file.items]]\n"
        "# builtin = \"copy-path\"\n"
        "# hidden = true                      # hide an item\n"
        "#\n"
        "# [[menu.file.items]]\n"
        "# builtin = \"paste\"\n"
        "# after = \"open\"                     # move it\n"
        "# label = \"Paste here\"               # and rename it\n"
        "#\n"
        "# [[menu.file.items]]\n"
        "# label = \"Print shipping label\"     # your own command\n"
        "# command = \"labeltrim --print %f\"   # %f the files, %n their names, %d the folder\n"
        "# when = { mime = [\"application/pdf\"], selection = \"one\" }\n"
        "# # when can also have: extension, path, location (local/nas/drive),\n"
        "# # kind (file/folder), requires = [\"program\"]\n"
        "# # and the entry: terminal, confirm, refresh, each = true\n"
        "#\n"
        "# [[menu.file.items]]\n"
        "# submenu = \"Send to\"                # group items\n"
        "# items = [ { builtin = \"move-to\" }, { builtin = \"copy-to\" } ]\n");
}

MenuContext MenuContext::fromVariant(const QVariantMap &map)
{
    MenuContext c;
    c.folder = map.value(QStringLiteral("folder")).toString();
    c.section = map.value(QStringLiteral("section")).toString();
    c.input = map.value(QStringLiteral("input")).toString();
    for (const QVariant &v : map.value(QStringLiteral("items")).toList()) {
        const QVariantMap m = v.toMap();
        Item item;
        item.path = m.value(QStringLiteral("path")).toString();
        item.isDir = m.value(QStringLiteral("isDir")).toBool();
        item.contentType = m.value(QStringLiteral("contentType")).toString();
        item.github = m.value(QStringLiteral("github")).toString();
        if (!item.path.isEmpty())
            c.items << item;
    }
    return c;
}

MenuLayout &MenuLayout::instance()
{
    static MenuLayout *layout = [] {
        // CROW_MENUS_FILE: tests point it at a temp file, never the real one.
        const QString override = qEnvironmentVariable("CROW_MENUS_FILE");
        const QString path = override.isEmpty() ? configDir() + QStringLiteral("/menus.toml") : override;
        if (override.isEmpty() && !QFile::exists(path)) {
            // First run: a commented example to edit (it changes nothing).
            QThreadPool::globalInstance()->start([path] {
                QDir().mkpath(QFileInfo(path).absolutePath());
                QSaveFile file(path);
                if (!QFile::exists(path) && file.open(QIODevice::WriteOnly)) {
                    file.write(MenuConfig::templateText());
                    file.commit();
                }
            });
        }
        return new MenuLayout(path);
    }();
    return *layout;
}

MenuLayout::MenuLayout(const QString &path, QObject *parent)
    : QObject(parent)
    , m_path(path)
{
    m_reloadTimer.setSingleShot(true);
    m_reloadTimer.setInterval(100);
    connect(&m_reloadTimer, &QTimer::timeout, this, [this] {
        load();
        watch();
    });
    const auto poke = [this] { m_reloadTimer.start(); };
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, poke);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, poke);
    load(); // a few kB from the local config folder
    watch();
}

void MenuLayout::watch()
{
    const QString dir = QFileInfo(m_path).absolutePath();
    if (QDir(dir).exists() && !m_watcher.directories().contains(dir))
        m_watcher.addPath(dir);
    if (QFile::exists(m_path) && !m_watcher.files().contains(m_path))
        m_watcher.addPath(m_path);
}

void MenuLayout::load()
{
    QFile file(m_path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (!m_config.menus.isEmpty()) {
            m_config = MenuConfig();
            Q_EMIT changed();
        }
        setProblem(QString());
        return;
    }
    MenuConfig config;
    QString error;
    if (!MenuConfig::parse(file.read(1024 * 1024), &config, &error)) {
        qCWarning(lcMenus).noquote() << m_path << error;
        setProblem(QStringLiteral("menus.toml %1").arg(error));
        return; // keep the last good menus
    }
    setProblem(QString());
    m_config = config;
    Q_EMIT changed();
}

void MenuLayout::setProblem(const QString &problem)
{
    if (problem == m_problem)
        return;
    m_problem = problem;
    Q_EMIT problemChanged();
}

void MenuLayout::setDetectorForTesting(const LocationDetector &detector)
{
    m_detector = detector;
    m_fixedDetector = true;
}

const LocationDetector &MenuLayout::detector()
{
    if (!m_fixedDetector && (!m_detectorAge.isValid() || m_detectorAge.elapsed() > 5000)) {
        m_detector = LocationDetector::fromSystem(); // /proc and ~/.config: local reads only
        m_detectorAge.restart();
    }
    return m_detector;
}

QString MenuLayout::menuFor(const QVariantMap &context) const
{
    const MenuContext c = MenuContext::fromVariant(context);
    if (c.items.isEmpty())
        return QStringLiteral("empty");
    for (const MenuContext::Item &item : c.items)
        if (!item.isDir)
            return QStringLiteral("file");
    return QStringLiteral("folder");
}

QList<MenuContext::Item> MenuLayout::matching(const MenuWhen &when, const MenuContext &context, bool *shown)
{
    *shown = false;
    if (!when.sections.isEmpty() && !when.sections.contains(context.section, Qt::CaseInsensitive))
        return {};
    for (const QString &program : when.programs) {
        auto it = m_installed.find(program);
        if (it == m_installed.end())
            it = m_installed.insert(program, !resolveProgram(program).isEmpty());
        if (!it.value())
            return {};
    }
    const auto locationOk = [&](const QString &path) {
        if (when.locations.isEmpty())
            return true;
        return when.locations.contains(kindName(detector().classify(path).kind));
    };
    const auto pathOk = [&](const QString &path) {
        if (when.paths.isEmpty())
            return true;
        for (const QString &glob : when.paths)
            if (pathGlob(glob).match(path).hasMatch())
                return true;
        return false;
    };
    const bool itemFilters = !when.mime.isEmpty() || !when.extensions.isEmpty()
        || (!when.kind.isEmpty() && when.kind != QLatin1String("any"));

    if (context.items.isEmpty()) {
        // Empty space: only the folder can be checked.
        if (itemFilters || !locationOk(context.folder) || !pathOk(context.folder))
            return {};
        *shown = countMatches(when.selection, 0);
        return {};
    }

    QList<MenuContext::Item> out;
    for (const MenuContext::Item &item : context.items) {
        if (when.kind == QLatin1String("file") && item.isDir)
            continue;
        if (when.kind == QLatin1String("folder") && !item.isDir)
            continue;
        if (!when.mime.isEmpty()) {
            bool ok = false;
            const QString type = item.isDir ? QStringLiteral("inode/directory") : item.contentType;
            for (const QString &glob : when.mime) {
                const QRegularExpression re(QRegularExpression::wildcardToRegularExpression(glob),
                                            QRegularExpression::CaseInsensitiveOption);
                ok = ok || re.match(type).hasMatch();
            }
            if (!ok)
                continue;
        }
        if (!when.extensions.isEmpty()) {
            const QString name = QFileInfo(item.path).fileName().toLower();
            bool ok = false;
            for (QString ext : when.extensions) {
                ext = ext.toLower();
                if (!ext.startsWith(QLatin1Char('.')))
                    ext.prepend(QLatin1Char('.'));
                ok = ok || name.endsWith(ext);
            }
            if (!ok)
                continue;
        }
        if (!pathOk(item.path) || !locationOk(item.path))
            continue;
        out << item;
    }
    *shown = !out.isEmpty() && countMatches(when.selection, int(out.size()));
    if (when.selection == QLatin1String("none"))
        *shown = false; // there is a selection
    return out;
}

QVariantList MenuLayout::layout(const QString &menu, const QVariantMap &context)
{
    return layout(menu, MenuContext::fromVariant(context));
}

// The working order of a menu: built-in ids, "|" separators, "actions",
// and config entries (keys "file/@3"). Pointers are into `spec`.
QList<MenuConfig::OrderNode> MenuConfig::orderFor(const QString &menu, const MenuSpec &spec)
{
    const QStringList defaults = defaultOrder(menu);
    // The working order: built-in ids, "|" separators, "actions", and
    // config entries by index ("#3").
    using Node = OrderNode;
    QList<Node> order;
    const auto indexOf = [&](const QString &id) -> qsizetype {
        for (qsizetype i = 0; i < order.size(); ++i) {
            const Node &n = order.at(i);
            if (!id.isEmpty() && (n.id == id || (n.entry && n.id.isEmpty() && n.entry->id == id)))
                return i;
        }
        return -1;
    };
    const auto place = [&](Node node, const MenuEntry &e) {
        const qsizetype anchor = indexOf(!e.before.isEmpty() ? e.before : e.after);
        if (anchor < 0)
            order.append(node);
        else
            order.insert(!e.before.isEmpty() ? anchor : anchor + 1, node);
    };
    QSet<QString> inSubmenus;
    std::function<void(const MenuEntry &)> collect = [&](const MenuEntry &e) {
        for (const MenuEntry &c : e.children) {
            if (c.type == MenuEntry::Builtin)
                inSubmenus.insert(c.id);
            collect(c);
        }
    };
    for (const MenuEntry &e : spec.entries)
        collect(e);

    const QString prefix = menu + QLatin1Char('/');
    if (!spec.full) {
        for (const QString &id : defaults)
            order.append({ id, nullptr, {}, inSubmenus.contains(id) });
        for (qsizetype i = 0; i < spec.entries.size(); ++i) {
            const MenuEntry &e = spec.entries.at(i);
            if (e.type == MenuEntry::Builtin) {
                const qsizetype at = indexOf(e.id);
                if (at < 0 || order.at(at).moved)
                    continue; // also placed in a submenu: the submenu wins
                Node node = order.takeAt(at);
                node.entry = &e;
                if (e.before.isEmpty() && e.after.isEmpty())
                    order.insert(at, node);
                else
                    place(node, e);
            } else if (e.type == MenuEntry::Actions) {
                const qsizetype at = indexOf(QStringLiteral("actions"));
                Node node = at >= 0 ? order.takeAt(at) : Node { QStringLiteral("actions"), nullptr, {} };
                place(node, e);
            } else if (e.type == MenuEntry::Submenu && e.before.isEmpty() && e.after.isEmpty()) {
                // Where its first built-in item used to be, else at the end.
                qsizetype at = -1;
                for (const MenuEntry &c : e.children)
                    if (at < 0 && c.type == MenuEntry::Builtin)
                        at = indexOf(c.id);
                const Node node { QString(), &e, prefix + QLatin1Char('@') + QString::number(i) };
                if (at < 0)
                    order.append(node);
                else
                    order.insert(at, node);
            } else {
                place({ QString(), &e, prefix + QLatin1Char('@') + QString::number(i) }, e);
            }
        }
    } else {
        QSet<QString> listed = inSubmenus;
        bool actionsListed = false;
        for (qsizetype i = 0; i < spec.entries.size(); ++i) {
            const MenuEntry &e = spec.entries.at(i);
            if (e.type == MenuEntry::Builtin) {
                order.append({ e.id, &e, {} });
                listed.insert(e.id);
            } else if (e.type == MenuEntry::Actions) {
                order.append({ QStringLiteral("actions"), nullptr, {} });
                actionsListed = true;
            } else {
                order.append({ QString(), &e, prefix + QLatin1Char('@') + QString::number(i) });
            }
        }
        // Built-in items the file leaves out go at the end: nothing vanishes
        // unnoticed (a new omanta item, say). hidden = true removes one.
        bool first = true;
        for (const QString &id : defaults) {
            if (id == QLatin1String("|") || listed.contains(id) || (id == QLatin1String("actions") && actionsListed))
                continue;
            if (first) {
                order.append({ QStringLiteral("|"), nullptr, {} });
                first = false;
            }
            order.append({ id, nullptr, {} });
        }
    }

    return order;
}

QVariantList MenuLayout::layout(const QString &menu, const MenuContext &context)
{
    m_installed.clear();
    const MenuSpec spec = m_config.menus.value(menu);
    const QList<MenuConfig::OrderNode> order = MenuConfig::orderFor(menu, spec);

    QVariantList out;
    for (const MenuConfig::OrderNode &n : std::as_const(order)) {
        if (n.moved)
            continue;
        if (n.id == QLatin1String("|")) {
            out << QVariantMap { { QStringLiteral("type"), QStringLiteral("separator") } };
        } else if (n.id == QLatin1String("actions")) {
            out << QVariantMap { { QStringLiteral("type"), QStringLiteral("actions") } };
        } else if (!n.id.isEmpty()) {
            const MenuEntry *e = n.entry;
            QVariantMap m { { QStringLiteral("type"), QStringLiteral("builtin") }, { QStringLiteral("id"), n.id } };
            if (e) {
                if (e->hidden)
                    continue;
                if (e->when) {
                    bool shown = false;
                    matching(*e->when, context, &shown);
                    if (!shown)
                        continue;
                }
                if (!e->label.isEmpty())
                    m.insert(QStringLiteral("label"), e->label);
                if (!e->icon.isEmpty())
                    m.insert(QStringLiteral("icon"), e->icon);
            }
            out << m;
        } else {
            out << resolve(menu, *n.entry, context, n.key);
        }
    }

    // GitHub projects (phase 7): their items at the end, inside ~/GitHub only.
    out << GithubFeature::instance().menuEntries(menu, context);

    // Tidy separators: none first, last, or twice in a row.
    QVariantList tidy;
    for (const QVariant &v : std::as_const(out)) {
        const bool sep = v.toMap().value(QStringLiteral("type")) == QLatin1String("separator");
        if (sep && (tidy.isEmpty() || tidy.last().toMap().value(QStringLiteral("type")) == QLatin1String("separator")))
            continue;
        tidy << v;
    }
    while (!tidy.isEmpty() && tidy.last().toMap().value(QStringLiteral("type")) == QLatin1String("separator"))
        tidy.removeLast();
    return tidy;
}

// One entry from the config (top level or inside a submenu), resolved:
// nothing when it's hidden or its conditions don't match. Keys: "file/@3"
// for top-level entry 3, "file/@3/1" for its second child, and so on.
QVariantList MenuLayout::resolve(const QString &menu, const MenuEntry &e, const MenuContext &context,
                                 const QString &key)
{
    if (e.hidden)
        return {};
    bool shown = true;
    QList<MenuContext::Item> items = context.items;
    if (e.when)
        items = matching(*e.when, context, &shown);
    if (!shown)
        return {};
    switch (e.type) {
    case MenuEntry::Separator:
        return { QVariantMap { { QStringLiteral("type"), QStringLiteral("separator") } } };
    case MenuEntry::Builtin: {
        QVariantMap m { { QStringLiteral("type"), QStringLiteral("builtin") }, { QStringLiteral("id"), e.id } };
        if (!e.label.isEmpty())
            m.insert(QStringLiteral("label"), e.label);
        if (!e.icon.isEmpty())
            m.insert(QStringLiteral("icon"), e.icon);
        return { m };
    }
    case MenuEntry::Action:
        return { QVariantMap { { QStringLiteral("type"), QStringLiteral("action") }, { QStringLiteral("id"), e.id } } };
    case MenuEntry::Actions:
        return { QVariantMap { { QStringLiteral("type"), QStringLiteral("actions") } } };
    case MenuEntry::Submenu: {
        QVariantList children;
        for (qsizetype j = 0; j < e.children.size(); ++j)
            children << resolve(menu, e.children.at(j), context, key + QLatin1Char('/') + QString::number(j));
        bool any = false;
        for (const QVariant &c : std::as_const(children))
            any = any || c.toMap().value(QStringLiteral("type")) != QLatin1String("separator");
        if (!any)
            return {}; // nothing to show inside: no empty submenu
        QVariantMap m { { QStringLiteral("type"), QStringLiteral("submenu") },
                        { QStringLiteral("label"), e.label },
                        { QStringLiteral("children"), children } };
        if (!e.icon.isEmpty())
            m.insert(QStringLiteral("icon"), e.icon);
        return { m };
    }
    case MenuEntry::Command: {
        // Without conditions, a command acts on the whole selection.
        QVariantMap m { { QStringLiteral("type"), QStringLiteral("command") },
                        { QStringLiteral("key"), key },
                        { QStringLiteral("label"), e.label },
                        { QStringLiteral("confirm"), e.confirm },
                        { QStringLiteral("count"), int(items.size()) } };
        if (!e.icon.isEmpty())
            m.insert(QStringLiteral("icon"), e.icon);
        return { m };
    }
    }
    return {};
}

const MenuEntry *MenuLayout::findCommand(const QString &key) const
{
    // "file/@3" or "file/@3/1/0"
    const QString menu = key.section(QLatin1Char('/'), 0, 0);
    const QString rest = key.section(QLatin1Char('@'), 1);
    const QStringList parts = rest.split(QLatin1Char('/'));
    const auto it = m_config.menus.constFind(menu);
    if (it == m_config.menus.constEnd() || parts.isEmpty())
        return nullptr;
    const QList<MenuEntry> *list = &it->entries;
    const MenuEntry *e = nullptr;
    for (const QString &part : parts) {
        bool ok = false;
        const int i = part.toInt(&ok);
        if (!ok || i < 0 || i >= list->size())
            return nullptr;
        e = &list->at(i);
        list = &e->children;
    }
    return e && e->type == MenuEntry::Command ? e : nullptr;
}

QList<QStringList> MenuLayout::invocations(const QString &key, const MenuContext &context) const
{
    const MenuEntry *e = findCommand(key);
    if (!e)
        return {};
    QList<MenuContext::Item> items = context.items;
    if (e->when) {
        bool shown = false;
        items = const_cast<MenuLayout *>(this)->matching(*e->when, context, &shown);
        if (!shown)
            return {};
    }
    bool ok = false;
    const QStringList tokens = splitWords(e->command, &ok);
    if (!ok || tokens.isEmpty())
        return {};
    const QString program = resolveProgram(tokens.first());
    if (program.isEmpty())
        return {};

    QList<QList<MenuContext::Item>> runs;
    if (e->each && !items.isEmpty()) {
        for (const MenuContext::Item &item : items)
            runs << QList<MenuContext::Item> { item };
    } else {
        runs << items;
    }

    QList<QStringList> argvs;
    for (const QList<MenuContext::Item> &set : std::as_const(runs)) {
        QStringList paths, names;
        for (const MenuContext::Item &item : set) {
            paths << item.path;
            names << QFileInfo(item.path).fileName();
        }
        QStringList argv { program };
        for (qsizetype t = 1; t < tokens.size(); ++t) {
            const QString &token = tokens.at(t);
            if (token == QLatin1String("%f")) {
                argv << paths;
            } else if (token == QLatin1String("%n")) {
                argv << names;
            } else {
                QString s = token;
                s.replace(QLatin1String("%%"), QStringLiteral("\x01"));
                s.replace(QLatin1String("%f"), paths.join(QLatin1Char(' ')));
                s.replace(QLatin1String("%n"), names.join(QLatin1Char(' ')));
                s.replace(QLatin1String("%d"), context.folder);
                s.replace(QStringLiteral("\x01"), QStringLiteral("%"));
                argv << s;
            }
        }
        argvs << argv;
    }

    if (!e->terminal)
        return argvs;
    // One floating terminal running the commands in turn (as omanta's
    // terminal actions do).
    QStringList shellParts;
    for (const QStringList &argv : std::as_const(argvs)) {
        QStringList quoted;
        for (const QString &part : argv)
            quoted << shellQuote(part);
        shellParts << quoted.join(QLatin1Char(' ')) + QStringLiteral(" || true");
    }
    const QString wrapper = resolveProgram(QStringLiteral("omarchy-launch-floating-terminal-with-presentation"));
    if (wrapper.isEmpty())
        return {};
    return { QStringList { wrapper, shellParts.join(QStringLiteral("; ")) } };
}

QString MenuLayout::run(const QString &key, const QVariantMap &context)
{
    return run(key, MenuContext::fromVariant(context));
}

QString MenuLayout::run(const QString &key, const MenuContext &context)
{
    if (key.startsWith(QLatin1String("github/")))
        return GithubFeature::instance().run(key, context);
    const MenuEntry *e = findCommand(key);
    if (!e)
        return tr("That menu item has changed; open the menu again.");
    const QList<QStringList> argvs = invocations(key, context);
    if (argvs.isEmpty()) {
        bool ok = false;
        const QString program = splitWords(e->command, &ok).value(0);
        if (e->terminal && resolveProgram(QStringLiteral("omarchy-launch-floating-terminal-with-presentation")).isEmpty())
            return tr("“%1” needs Omarchy's floating terminal, which isn't installed.").arg(e->label);
        return tr("Couldn't run “%1”: “%2” isn't installed or can't be found.").arg(e->label, program);
    }
    const QString folder = context.folder;
    const QString workDir = folder.startsWith(QLatin1Char('/')) ? folder : QDir::homePath();
    for (const QStringList &argv : argvs) {
        if (!e->refresh) {
            if (!QProcess::startDetached(argv.first(), argv.mid(1), workDir))
                return tr("Couldn't start “%1”.").arg(e->label);
            continue;
        }
        auto *process = new QProcess(this);
        process->setProgram(argv.first());
        process->setArguments(argv.mid(1));
        process->setWorkingDirectory(workDir);
        process->setProcessChannelMode(QProcess::ForwardedChannels);
        connect(process, &QProcess::finished, this, [this, process, folder] {
            process->deleteLater();
            Q_EMIT commandFinished(folder, true);
        });
        connect(process, &QProcess::errorOccurred, this, [this, process, folder](QProcess::ProcessError error) {
            if (error != QProcess::FailedToStart)
                return;
            qCWarning(lcMenus) << "couldn't start" << process->program() << process->errorString();
            process->deleteLater();
            Q_EMIT commandFinished(folder, false);
        });
        process->start();
    }
    return {};
}

// ---- crow-files: the menu editor (phase 4 step 3) -------------------------
//
// The editor works on one menu at a time as a plain list of entries (maps,
// see toMap), every built-in item listed, hidden ones included. Saving
// writes that menu as layout = "full" and the other menus as they were;
// the file is checked by parsing it back before it's written, and the old
// one is kept as menus.toml.bak.

namespace {

QString tomlString(const QString &s)
{
    QString out = QStringLiteral("\"");
    for (const QChar c : s) {
        switch (c.unicode()) {
        case '"': out += QStringLiteral("\\\""); break;
        case '\\': out += QStringLiteral("\\\\"); break;
        case '\n': out += QStringLiteral("\\n"); break;
        case '\t': out += QStringLiteral("\\t"); break;
        case '\r': out += QStringLiteral("\\r"); break;
        default:
            if (c.unicode() < 0x20 || c.unicode() == 0x7f)
                out += QStringLiteral("\\u%1").arg(int(c.unicode()), 4, 16, QLatin1Char('0'));
            else
                out += c;
        }
    }
    return out + QLatin1Char('"');
}

QString tomlList(const QStringList &list)
{
    QStringList parts;
    for (const QString &s : list)
        parts << tomlString(s);
    return QLatin1Char('[') + parts.join(QStringLiteral(", ")) + QLatin1Char(']');
}

const char *typeName(MenuEntry::Type type)
{
    switch (type) {
    case MenuEntry::Builtin: return "builtin";
    case MenuEntry::Separator: return "separator";
    case MenuEntry::Submenu: return "submenu";
    case MenuEntry::Command: return "command";
    case MenuEntry::Action: return "action";
    case MenuEntry::Actions: return "actions";
    }
    return "builtin";
}

void renderEntry(QString &out, const QString &table, const MenuEntry &e)
{
    out += QStringLiteral("\n[[%1]]\n").arg(table);
    const auto line = [&](const char *key, const QString &value) {
        out += QLatin1String(key) + QStringLiteral(" = ") + value + QLatin1Char('\n');
    };
    switch (e.type) {
    case MenuEntry::Builtin: line("builtin", tomlString(e.id)); break;
    case MenuEntry::Separator: line("separator", QStringLiteral("true")); break;
    case MenuEntry::Actions: line("actions", QStringLiteral("true")); break;
    case MenuEntry::Action: line("action", tomlString(e.id)); break;
    case MenuEntry::Submenu: line("submenu", tomlString(e.label)); break;
    case MenuEntry::Command:
        line("label", tomlString(e.label));
        line("command", tomlString(e.command));
        break;
    }
    if ((e.type == MenuEntry::Command || e.type == MenuEntry::Submenu) && !e.id.isEmpty())
        line("id", tomlString(e.id));
    if (e.type == MenuEntry::Builtin && !e.label.isEmpty())
        line("label", tomlString(e.label));
    const bool canDress = e.type == MenuEntry::Builtin || e.type == MenuEntry::Submenu || e.type == MenuEntry::Command;
    if (canDress && !e.icon.isEmpty())
        line("icon", tomlString(e.icon));
    const bool canHide = e.type != MenuEntry::Separator && e.type != MenuEntry::Actions;
    if (canHide && e.hidden)
        line("hidden", QStringLiteral("true"));
    if (!e.before.isEmpty())
        line("before", tomlString(e.before));
    else if (!e.after.isEmpty())
        line("after", tomlString(e.after));
    if (e.type == MenuEntry::Command) {
        if (e.terminal) line("terminal", QStringLiteral("true"));
        if (e.confirm) line("confirm", QStringLiteral("true"));
        if (e.refresh) line("refresh", QStringLiteral("true"));
        if (e.each) line("each", QStringLiteral("true"));
    }
    if (canHide && e.when && !e.when->isEmpty()) {
        const MenuWhen &w = *e.when;
        QStringList parts;
        const auto list = [&](const char *key, const QStringList &values) {
            if (!values.isEmpty())
                parts << QLatin1String(key) + QStringLiteral(" = ") + tomlList(values);
        };
        list("mime", w.mime);
        list("extension", w.extensions);
        list("path", w.paths);
        list("location", w.locations);
        if (!w.selection.isEmpty())
            parts << QStringLiteral("selection = ") + tomlString(w.selection);
        if (!w.kind.isEmpty())
            parts << QStringLiteral("kind = ") + tomlString(w.kind);
        list("requires", w.programs);
        list("section", w.sections);
        line("when", QStringLiteral("{ ") + parts.join(QStringLiteral(", ")) + QStringLiteral(" }"));
    }
    if (e.type == MenuEntry::Submenu && e.children.isEmpty())
        line("items", QStringLiteral("[]")); // an empty submenu, just made
    // Children last: after [[….items.items]] the parent's keys are closed.
    for (const MenuEntry &c : e.children)
        renderEntry(out, table + QStringLiteral(".items"), c);
}

QStringList stringList(const QVariant &v)
{
    QStringList out;
    if (v.typeId() == QMetaType::QString) {
        // Typed in a field: "jpg, png" or "jpg png".
        for (const QString &part : v.toString().split(QRegularExpression(QStringLiteral("[,\\s]+")), Qt::SkipEmptyParts))
            out << part;
        return out;
    }
    for (const QVariant &item : v.toList()) {
        const QString s = item.toString().trimmed();
        if (!s.isEmpty())
            out << s;
    }
    return out;
}

// What a built-in item does for a sample: "yes", "no" (omanta hides it
// there) or "maybe" (it depends on more than the sample shows).
QString builtinShows(const QString &menu, const QString &id, const MenuContext &c)
{
    const bool inTrash = c.folder.startsWith(QLatin1String("trash:"));
    const bool network = c.folder.startsWith(QLatin1String("network:"));
    if (menu == QLatin1String("sidebar")) {
        if (id == QLatin1String("reorder-bookmarks") || id == QLatin1String("remove-bookmark"))
            return c.section.compare(QLatin1String("Bookmarks"), Qt::CaseInsensitive) == 0 ? QStringLiteral("yes")
                                                                                          : QStringLiteral("no");
        if (id == QLatin1String("empty-trash"))
            return inTrash ? QStringLiteral("yes") : QStringLiteral("no");
        return QStringLiteral("yes");
    }
    if (menu == QLatin1String("tab"))
        return QStringLiteral("yes");
    if (id == QLatin1String("restore") || id == QLatin1String("empty-trash"))
        return inTrash ? QStringLiteral("yes") : QStringLiteral("no");
    if (id == QLatin1String("trash"))
        return inTrash ? QStringLiteral("no") : QStringLiteral("yes");
    if (id == QLatin1String("forget-connection"))
        return network ? QStringLiteral("yes") : QStringLiteral("no");
    if (id == QLatin1String("extract-here") || id == QLatin1String("extract-to")) {
        static const QRegularExpression archive(QStringLiteral("zip|tar|7z|rar|compressed|archive"));
        for (const MenuContext::Item &item : c.items)
            if (!item.isDir && archive.match(item.contentType).hasMatch())
                return QStringLiteral("yes");
        return QStringLiteral("no");
    }
    // Settings, templates and what's installed decide these.
    if (id == QLatin1String("create-link") || id == QLatin1String("delete") || id == QLatin1String("new-document")
        || id == QLatin1String("open-with"))
        return QStringLiteral("maybe");
    return QStringLiteral("yes");
}

QStringList actionIds(const QList<MenuEntry> &entries)
{
    QStringList ids;
    for (const MenuEntry &e : entries) {
        if (e.type == MenuEntry::Action)
            ids << e.id;
        ids << actionIds(e.children);
    }
    return ids;
}

} // namespace

QString MenuConfig::builtinLabel(const QString &menu, const QString &id)
{
    static const QHash<QString, QString> labels = {
        { QStringLiteral("open"), QStringLiteral("Open") },
        { QStringLiteral("open-with"), QStringLiteral("Open With") },
        { QStringLiteral("preview"), QStringLiteral("Preview") },
        { QStringLiteral("open-in-terminal"), QStringLiteral("Open in Terminal") },
        { QStringLiteral("open-in-new-tab"), QStringLiteral("Open in New Tab") },
        { QStringLiteral("bookmark"), QStringLiteral("Bookmark This Folder") },
        { QStringLiteral("star"), QStringLiteral("Star") },
        { QStringLiteral("cut"), QStringLiteral("Cut") },
        { QStringLiteral("copy"), QStringLiteral("Copy") },
        { QStringLiteral("copy-path"), QStringLiteral("Copy Path") },
        { QStringLiteral("paste"), QStringLiteral("Paste") },
        { QStringLiteral("move-to"), QStringLiteral("Move to…") },
        { QStringLiteral("copy-to"), QStringLiteral("Copy to…") },
        { QStringLiteral("create-link"), QStringLiteral("Create Link") },
        { QStringLiteral("new-folder"), QStringLiteral("New Folder") },
        { QStringLiteral("new-document"), QStringLiteral("New Document") },
        { QStringLiteral("rename"), QStringLiteral("Rename…") },
        { QStringLiteral("compress"), QStringLiteral("Compress…") },
        { QStringLiteral("extract-here"), QStringLiteral("Extract Here") },
        { QStringLiteral("extract-to"), QStringLiteral("Extract to…") },
        { QStringLiteral("forget-connection"), QStringLiteral("Forget Connection") },
        { QStringLiteral("restore"), QStringLiteral("Restore from Trash") },
        { QStringLiteral("empty-trash"), QStringLiteral("Empty Trash…") },
        { QStringLiteral("trash"), QStringLiteral("Move to Trash") },
        { QStringLiteral("delete"), QStringLiteral("Delete Permanently…") },
        { QStringLiteral("properties"), QStringLiteral("Properties") },
        { QStringLiteral("show-hidden"), QStringLiteral("Show Hidden Files") },
        { QStringLiteral("reload"), QStringLiteral("Reload") },
        { QStringLiteral("reorder-bookmarks"), QStringLiteral("Reorder Bookmarks") },
        { QStringLiteral("remove-bookmark"), QStringLiteral("Remove Bookmark") },
        { QStringLiteral("new-tab"), QStringLiteral("New Tab") },
        { QStringLiteral("copy-location"), QStringLiteral("Copy Location") },
        { QStringLiteral("close-other-tabs"), QStringLiteral("Close Other Tabs") },
        { QStringLiteral("close-tabs-to-right"), QStringLiteral("Close Tabs to the Right") },
        { QStringLiteral("close-tab"), QStringLiteral("Close Tab") },
    };
    Q_UNUSED(menu);
    return labels.value(id, id);
}

QByteArray MenuConfig::render() const
{
    QString out = QString::fromUtf8(referenceText());
    out += QStringLiteral("#\n# Saved by Crow Files' menu editor. Hand edits are fine too.\n");
    for (const QString &name : menuNames()) {
        const auto it = menus.constFind(name);
        if (it == menus.constEnd() || (!it->full && it->entries.isEmpty()))
            continue;
        out += QStringLiteral("\n[menu.%1]\n").arg(name);
        if (it->full)
            out += QStringLiteral("layout = \"full\"\n");
        for (const MenuEntry &e : it->entries)
            renderEntry(out, QStringLiteral("menu.%1.items").arg(name), e);
    }
    return out.toUtf8();
}

QVariantMap MenuConfig::toMap(const QString &menu, const MenuEntry &e, const QHash<QString, QString> &actionNames)
{
    QVariantMap m {
        { QStringLiteral("type"), QString::fromLatin1(typeName(e.type)) },
        { QStringLiteral("id"), e.id },
        { QStringLiteral("label"), e.label },
        { QStringLiteral("icon"), e.icon },
        { QStringLiteral("hidden"), e.hidden },
    };
    if (e.type == MenuEntry::Builtin)
        m.insert(QStringLiteral("defaultLabel"), builtinLabel(menu, e.id));
    if (e.type == MenuEntry::Action)
        m.insert(QStringLiteral("defaultLabel"), actionNames.contains(e.id)
                                                     ? actionNames.value(e.id)
                                                     : QStringLiteral("%1 (not installed)").arg(e.id));
    if (e.type == MenuEntry::Command) {
        m.insert(QStringLiteral("command"), e.command);
        m.insert(QStringLiteral("terminal"), e.terminal);
        m.insert(QStringLiteral("confirm"), e.confirm);
        m.insert(QStringLiteral("refresh"), e.refresh);
        m.insert(QStringLiteral("each"), e.each);
    }
    if (e.when && !e.when->isEmpty()) {
        const MenuWhen &w = *e.when;
        m.insert(QStringLiteral("when"), QVariantMap {
            { QStringLiteral("mime"), w.mime },
            { QStringLiteral("extension"), w.extensions },
            { QStringLiteral("path"), w.paths },
            { QStringLiteral("location"), w.locations },
            { QStringLiteral("selection"), w.selection },
            { QStringLiteral("kind"), w.kind },
            { QStringLiteral("requires"), w.programs },
            { QStringLiteral("section"), w.sections },
        });
    }
    if (e.type == MenuEntry::Submenu) {
        QVariantList children;
        for (const MenuEntry &c : e.children)
            children << toMap(menu, c, actionNames);
        m.insert(QStringLiteral("children"), children);
    }
    return m;
}

MenuEntry MenuConfig::fromMap(const QVariantMap &m)
{
    static const QHash<QString, MenuEntry::Type> types = {
        { QStringLiteral("builtin"), MenuEntry::Builtin },  { QStringLiteral("separator"), MenuEntry::Separator },
        { QStringLiteral("submenu"), MenuEntry::Submenu },  { QStringLiteral("command"), MenuEntry::Command },
        { QStringLiteral("action"), MenuEntry::Action },    { QStringLiteral("actions"), MenuEntry::Actions },
    };
    MenuEntry e;
    e.type = types.value(m.value(QStringLiteral("type")).toString(), MenuEntry::Separator);
    e.id = m.value(QStringLiteral("id")).toString().trimmed();
    e.label = m.value(QStringLiteral("label")).toString();
    e.icon = m.value(QStringLiteral("icon")).toString().trimmed();
    e.hidden = m.value(QStringLiteral("hidden")).toBool();
    e.command = m.value(QStringLiteral("command")).toString().trimmed();
    e.terminal = m.value(QStringLiteral("terminal")).toBool();
    e.confirm = m.value(QStringLiteral("confirm")).toBool();
    e.refresh = m.value(QStringLiteral("refresh")).toBool();
    e.each = m.value(QStringLiteral("each")).toBool();
    const QVariantMap when = m.value(QStringLiteral("when")).toMap();
    if (!when.isEmpty()) {
        MenuWhen w;
        w.mime = stringList(when.value(QStringLiteral("mime")));
        w.extensions = stringList(when.value(QStringLiteral("extension")));
        w.paths = stringList(when.value(QStringLiteral("path")));
        w.locations = stringList(when.value(QStringLiteral("location")));
        w.selection = when.value(QStringLiteral("selection")).toString().trimmed();
        w.kind = when.value(QStringLiteral("kind")).toString().trimmed();
        if (w.kind == QLatin1String("any"))
            w.kind.clear();
        w.programs = stringList(when.value(QStringLiteral("requires")));
        w.sections = stringList(when.value(QStringLiteral("section")));
        if (!w.isEmpty())
            e.when = w;
    }
    for (const QVariant &c : m.value(QStringLiteral("children")).toList())
        e.children << fromMap(c.toMap());
    return e;
}

MenuLayout::MenuLayout(const MenuConfig &config, const LocationDetector &detector)
    : m_config(config)
    , m_detector(detector)
    , m_fixedDetector(true)
{
}

QVariantList MenuLayout::editable(const QString &menu, const QVariantList &actions)
{
    return editableFor(menu, m_config.menus.value(menu), actions);
}

QVariantList MenuLayout::defaults(const QString &menu, const QVariantList &actions)
{
    return editableFor(menu, MenuSpec(), actions);
}

QVariantList MenuLayout::editableFor(const QString &menu, const MenuSpec &spec, const QVariantList &actions)
{
    QHash<QString, QString> names;
    QStringList installed;
    for (const QVariant &v : actions) {
        const QVariantMap a = v.toMap();
        const QString id = a.value(QStringLiteral("id")).toString();
        names.insert(id, a.value(QStringLiteral("name")).toString());
        installed << id;
    }
    const QStringList listed = actionIds(spec.entries);
    QVariantList out;
    for (const MenuConfig::OrderNode &n : MenuConfig::orderFor(menu, spec)) {
        if (n.moved)
            continue;
        if (n.id == QLatin1String("|")) {
            out << QVariantMap { { QStringLiteral("type"), QStringLiteral("separator") } };
        } else if (n.id == QLatin1String("actions")) {
            // Each action file as an item of its own, then the place for
            // ones added later.
            for (const QString &id : std::as_const(installed)) {
                if (listed.contains(id))
                    continue;
                MenuEntry e;
                e.type = MenuEntry::Action;
                e.id = id;
                out << MenuConfig::toMap(menu, e, names);
            }
            out << QVariantMap { { QStringLiteral("type"), QStringLiteral("actions") } };
        } else if (!n.id.isEmpty()) {
            MenuEntry e;
            if (n.entry)
                e = *n.entry;
            e.type = MenuEntry::Builtin;
            e.id = n.id;
            e.before.clear();
            e.after.clear();
            out << MenuConfig::toMap(menu, e, names);
        } else {
            MenuEntry e = *n.entry;
            e.before.clear();
            e.after.clear();
            out << MenuConfig::toMap(menu, e, names);
        }
    }
    return out;
}

QVariantList MenuLayout::resetItem(const QString &menu, const QVariantList &entries, const QString &id)
{
    // Take it out, wherever it is.
    std::function<QVariantList(const QVariantList &)> without = [&](const QVariantList &list) {
        QVariantList out;
        for (const QVariant &v : list) {
            QVariantMap m = v.toMap();
            const QString type = m.value(QStringLiteral("type")).toString();
            if (type == QLatin1String("builtin") && m.value(QStringLiteral("id")) == id)
                continue;
            if (type == QLatin1String("submenu"))
                m.insert(QStringLiteral("children"), without(m.value(QStringLiteral("children")).toList()));
            out << m;
        }
        return out;
    };
    QVariantList list = without(entries);
    const QStringList order = MenuConfig::defaultOrder(menu);
    const qsizetype d = order.indexOf(id);
    if (d < 0)
        return entries;
    const auto topIndex = [&](const QString &other) -> qsizetype {
        for (qsizetype i = 0; i < list.size(); ++i) {
            const QVariantMap m = list.at(i).toMap();
            if (m.value(QStringLiteral("type")) == QLatin1String("builtin") && m.value(QStringLiteral("id")) == other)
                return i;
        }
        return -1;
    };
    qsizetype at = -1;
    // Next to a neighbour from its own group (no separator between them).
    for (qsizetype i = d - 1; i >= 0 && at < 0 && order.at(i) != QLatin1String("|"); --i) {
        const qsizetype j = topIndex(order.at(i));
        if (j >= 0)
            at = j + 1;
    }
    for (qsizetype i = d + 1; i < order.size() && at < 0 && order.at(i) != QLatin1String("|"); ++i) {
        const qsizetype j = topIndex(order.at(i));
        if (j >= 0)
            at = j;
    }
    // Else before the first item that comes after it in omanta's order.
    for (qsizetype i = d + 1; i < order.size() && at < 0; ++i) {
        const qsizetype j = topIndex(order.at(i));
        if (j >= 0)
            at = j;
    }
    MenuEntry e;
    e.type = MenuEntry::Builtin;
    e.id = id;
    const QVariantMap fresh = MenuConfig::toMap(menu, e, {});
    if (at < 0)
        list << fresh;
    else
        list.insert(at, fresh);
    return list;
}

QVariantList MenuLayout::samples(const QString &menu, const QVariantMap &current)
{
    const QString home = QDir::homePath();
    const auto item = [](const QString &path, bool isDir, const QString &type) {
        return QVariantMap { { QStringLiteral("path"), path }, { QStringLiteral("isDir"), isDir },
                             { QStringLiteral("contentType"), type } };
    };
    const auto sample = [](const QString &label, const QString &folder, const QVariantList &items,
                           const QString &section = QString()) {
        return QVariantMap { { QStringLiteral("label"), label },
                             { QStringLiteral("context"),
                               QVariantMap { { QStringLiteral("folder"), folder },
                                             { QStringLiteral("items"), items },
                                             { QStringLiteral("section"), section } } } };
    };
    QVariantList out;
    if (!current.isEmpty() && menuFor(current) == menu
        && (menu == QLatin1String("file") || menu == QLatin1String("folder") || menu == QLatin1String("empty")))
        out << QVariantMap { { QStringLiteral("label"), tr("What's selected now") }, { QStringLiteral("context"), current } };
    const QString pictures = home + QStringLiteral("/Pictures");
    const QString documents = home + QStringLiteral("/Documents");
    if (menu == QLatin1String("file")) {
        out << sample(tr("One photo"), pictures, { item(pictures + QStringLiteral("/holiday.jpg"), false, QStringLiteral("image/jpeg")) });
        out << sample(tr("A PDF"), documents, { item(documents + QStringLiteral("/invoice.pdf"), false, QStringLiteral("application/pdf")) });
        out << sample(tr("Two photos and a PDF"), documents,
                      { item(documents + QStringLiteral("/scan-1.jpg"), false, QStringLiteral("image/jpeg")),
                        item(documents + QStringLiteral("/scan-2.jpg"), false, QStringLiteral("image/jpeg")),
                        item(documents + QStringLiteral("/invoice.pdf"), false, QStringLiteral("application/pdf")) });
        out << sample(tr("A zip file"), home + QStringLiteral("/Downloads"),
                      { item(home + QStringLiteral("/Downloads/photos.zip"), false, QStringLiteral("application/zip")) });
        out << sample(tr("A file in the Trash"), QStringLiteral("trash:///"),
                      { item(QStringLiteral("trash:///notes.txt"), false, QStringLiteral("text/plain")) });
    } else if (menu == QLatin1String("folder")) {
        out << sample(tr("One folder"), pictures, { item(pictures + QStringLiteral("/Holidays"), true, QString()) });
        out << sample(tr("Two folders"), pictures, { item(pictures + QStringLiteral("/Holidays"), true, QString()),
                                                    item(pictures + QStringLiteral("/Family"), true, QString()) });
    } else if (menu == QLatin1String("empty")) {
        out << sample(tr("Empty space in Pictures"), pictures, {});
        out << sample(tr("Empty space in the Trash"), QStringLiteral("trash:///"), {});
    } else if (menu == QLatin1String("sidebar")) {
        out << sample(tr("A bookmark"), documents, { item(documents, true, QStringLiteral("inode/directory")) },
                      QStringLiteral("Bookmarks"));
        out << sample(tr("Home (a place)"), home, { item(home, true, QStringLiteral("inode/directory")) },
                      QStringLiteral("Places"));
        out << sample(tr("Trash"), QStringLiteral("trash:///"),
                      { item(QStringLiteral("trash:///"), true, QStringLiteral("inode/directory")) }, QStringLiteral("Places"));
    } else if (menu == QLatin1String("tab")) {
        out << sample(tr("A tab showing Pictures"), pictures, { item(pictures, true, QStringLiteral("inode/directory")) });
    }
    return out;
}

QVariantList MenuLayout::preview(const QString &menu, const QVariantList &entries, const QVariantMap &context,
                                 const QVariantList &actions)
{
    MenuConfig config = m_config;
    MenuSpec spec;
    spec.full = true;
    for (const QVariant &v : entries)
        spec.entries << MenuConfig::fromMap(v.toMap());
    config.menus.insert(menu, spec);
    MenuLayout draft(config, detector());
    const MenuContext c = MenuContext::fromVariant(context);
    QHash<QString, QString> names;
    for (const QVariant &v : actions)
        names.insert(v.toMap().value(QStringLiteral("id")).toString(), v.toMap().value(QStringLiteral("name")).toString());

    std::function<QVariantList(const QVariantList &)> dress = [&](const QVariantList &list) {
        QVariantList out;
        for (const QVariant &v : list) {
            QVariantMap m = v.toMap();
            const QString type = m.value(QStringLiteral("type")).toString();
            if (type == QLatin1String("builtin")) {
                const QString id = m.value(QStringLiteral("id")).toString();
                const QString shows = builtinShows(menu, id, c);
                if (shows == QLatin1String("no"))
                    continue;
                if (m.value(QStringLiteral("label")).toString().isEmpty())
                    m.insert(QStringLiteral("label"), MenuConfig::builtinLabel(menu, id));
                m.insert(QStringLiteral("sometimes"), shows == QLatin1String("maybe"));
            } else if (type == QLatin1String("action")) {
                const QString id = m.value(QStringLiteral("id")).toString();
                if (!names.contains(id))
                    continue;
                m.insert(QStringLiteral("label"), names.value(id));
                m.insert(QStringLiteral("sometimes"), true); // its own file types decide
            } else if (type == QLatin1String("actions")) {
                continue; // action files added later
            } else if (type == QLatin1String("submenu")) {
                const QVariantList children = dress(m.value(QStringLiteral("children")).toList());
                bool any = false;
                for (const QVariant &child : children)
                    any = any || child.toMap().value(QStringLiteral("type")) != QLatin1String("separator");
                if (!any)
                    continue;
                m.insert(QStringLiteral("children"), children);
            } else if (type == QLatin1String("command")) {
                const QList<QStringList> runs = draft.invocations(m.value(QStringLiteral("key")).toString(), c);
                QStringList lines;
                for (const QStringList &argv : runs) {
                    QStringList quoted;
                    for (const QString &part : argv)
                    {
                        static const QRegularExpression plain(QStringLiteral("^[A-Za-z0-9_@%+=:,./~-]+$"));
                        const QString shown = part == argv.first() ? QFileInfo(part).fileName() : part;
                        quoted << (plain.match(shown).hasMatch() ? shown : shellQuote(shown));
                    }
                    lines << quoted.join(QLatin1Char(' '));
                }
                m.insert(QStringLiteral("runs"), lines.isEmpty() ? tr("can't run: the program isn't installed")
                                                                 : lines.join(QLatin1Char('\n')));
            }
            out << m;
        }
        // Separators: none first, last or twice in a row.
        QVariantList tidy;
        for (const QVariant &v : std::as_const(out)) {
            const bool sep = v.toMap().value(QStringLiteral("type")) == QLatin1String("separator");
            if (sep && (tidy.isEmpty() || tidy.last().toMap().value(QStringLiteral("type")) == QLatin1String("separator")))
                continue;
            tidy << v;
        }
        while (!tidy.isEmpty() && tidy.last().toMap().value(QStringLiteral("type")) == QLatin1String("separator"))
            tidy.removeLast();
        return tidy;
    };
    return dress(draft.layout(menu, c));
}

QString MenuLayout::save(const QString &menu, const QVariantList &entries)
{
    if (!MenuConfig::menuNames().contains(menu))
        return tr("There's no “%1” menu.").arg(menu);
    MenuConfig config = m_config;
    MenuSpec spec;
    spec.full = true;
    for (const QVariant &v : entries)
        spec.entries << MenuConfig::fromMap(v.toMap());
    config.menus.insert(menu, spec);
    const QByteArray text = config.render();
    MenuConfig check;
    QString error;
    if (!MenuConfig::parse(text, &check, &error))
        return tr("Not saved: %1").arg(error);
    if (m_path.isEmpty())
        return tr("Not saved: no menus file.");
    QDir().mkpath(QFileInfo(m_path).absolutePath());
    if (QFile::exists(m_path)) {
        const QString backup = m_path + QStringLiteral(".bak");
        QFile::remove(backup);
        QFile::copy(m_path, backup);
    }
    QSaveFile file(m_path);
    if (!file.open(QIODevice::WriteOnly) || file.write(text) != text.size() || !file.commit())
        return tr("Couldn't save %1: %2").arg(m_path, file.errorString());
    load();
    watch();
    return {};
}

} // namespace crow

#include "moc_MenuLayout.cpp" // own object file: using one class never pulls in the others
