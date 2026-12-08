#include "SidebarLayout.h"

#include "CrowPaths.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QRegularExpression>
#include <QSaveFile>
#include <QThreadPool>
#include <QUrl>

#include <toml++/toml.hpp>

#include <algorithm>

Q_LOGGING_CATEGORY(lcSidebar, "crow.sidebar")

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

int lineOf(const toml::node &node)
{
    return int(node.source().begin.line);
}

// "~/x", "/x" or "file:///x" → "/x"; other URIs ("smb://…") as written,
// without a trailing slash.
QString normalLocation(const QString &text)
{
    QString s = text.trimmed();
    if (s.startsWith(QLatin1String("file://")))
        s = QUrl(s).toLocalFile();
    if (s.startsWith(QLatin1Char('~')) || s.startsWith(QLatin1Char('/')))
        return expandHome(s);
    while (s.endsWith(QLatin1Char('/')) && !s.endsWith(QLatin1String(":///")) && !s.endsWith(QLatin1String("://")))
        s.chop(1);
    return s;
}

bool looksLikeLocation(const QString &s)
{
    return s.startsWith(QLatin1Char('/')) || s.startsWith(QLatin1Char('~')) || s.contains(QLatin1String(":/"));
}

QString builtinLocation(const QString &id)
{
    if (id == QLatin1String("home"))
        return QDir::homePath();
    return id + QStringLiteral(":///");
}

QString iconUrl(const QString &names)
{
    return QStringLiteral("image://fileicon/") + names;
}

const QRegularExpression &idPattern()
{
    static const QRegularExpression re(QStringLiteral("^[a-z0-9][a-z0-9_-]*$"));
    return re;
}

} // namespace

// ---- the file ---------------------------------------------------------------

const QStringList &SidebarConfig::builtinSections()
{
    static const QStringList ids = { QStringLiteral("places"), QStringLiteral("bookmarks"), QStringLiteral("devices") };
    return ids;
}

QString SidebarConfig::builtinSectionTitle(const QString &id)
{
    if (id == QLatin1String("places"))
        return QStringLiteral("Places");
    if (id == QLatin1String("bookmarks"))
        return QStringLiteral("Bookmarks");
    if (id == QLatin1String("devices"))
        return QStringLiteral("Devices");
    return {};
}

const QStringList &SidebarConfig::builtinIds()
{
    static const QStringList ids = { QStringLiteral("home"), QStringLiteral("recent"), QStringLiteral("starred"),
                                     QStringLiteral("network"), QStringLiteral("trash") };
    return ids;
}

const QStringList &SidebarConfig::searchTypes()
{
    static const QStringList types = { QStringLiteral("any"), QStringLiteral("folders"), QStringLiteral("documents"),
                                       QStringLiteral("illustration"), QStringLiteral("music"), QStringLiteral("pdf"),
                                       QStringLiteral("pictures"), QStringLiteral("presentations"),
                                       QStringLiteral("spreadsheets"), QStringLiteral("text"), QStringLiteral("videos") };
    return types;
}

const QStringList &SidebarConfig::searchChanged()
{
    static const QStringList ranges = { QStringLiteral("any"), QStringLiteral("today"), QStringLiteral("yesterday"),
                                        QStringLiteral("week"), QStringLiteral("month"), QStringLiteral("year") };
    return ranges;
}

QStringList SidebarConfig::sectionOrder() const
{
    QStringList order;
    for (const SidebarSection &s : sections)
        order << s.id;
    for (const QString &id : builtinSections())
        if (!order.contains(id))
            order << id;
    return order;
}

const SidebarSection *SidebarConfig::section(const QString &id) const
{
    for (const SidebarSection &s : sections)
        if (s.id == id)
            return &s;
    return nullptr;
}

bool SidebarConfig::parse(const QByteArray &text, SidebarConfig *out, QString *error)
{
    SidebarConfig config;
    try {
        const toml::table root = toml::parse(std::string_view(text.constData(), size_t(text.size())));
        rejectUnknownKeys(root, { "headers", "section", "entry" }, QString());
        config.headers = getBool(root, "headers");

        if (const toml::node *node = root.get("section")) {
            const toml::array *array = node->as_array();
            if (!array)
                fail(node, QStringLiteral("sections are written as [[section]]"));
            for (const toml::node &item : *array) {
                const toml::table *t = item.as_table();
                if (!t)
                    fail(&item, QStringLiteral("sections are written as [[section]]"));
                rejectUnknownKeys(*t, { "id", "name", "hidden" }, QStringLiteral(" in a [[section]]"));
                SidebarSection s;
                s.line = lineOf(item);
                s.id = getString(*t, "id");
                if (s.id.isEmpty())
                    fail(&item, QStringLiteral("a [[section]] needs an id, such as id = \"places\" or id = \"cloud\""));
                if (!idPattern().match(s.id).hasMatch())
                    fail(t->get("id"), QStringLiteral("a section id is one lower-case word, such as \"cloud\""));
                if (config.section(s.id))
                    fail(t->get("id"), QStringLiteral("section \"%1\" is listed twice").arg(s.id));
                s.name = getString(*t, "name");
                s.hidden = getBool(*t, "hidden");
                config.sections << s;
            }
        }

        if (const toml::node *node = root.get("entry")) {
            const toml::array *array = node->as_array();
            if (!array)
                fail(node, QStringLiteral("entries are written as [[entry]]"));
            for (const toml::node &item : *array) {
                const toml::table *t = item.as_table();
                if (!t)
                    fail(&item, QStringLiteral("entries are written as [[entry]]"));
                rejectUnknownKeys(*t, { "match", "path", "search", "separator", "name", "icon", "section", "hidden",
                                        "pinned", "text", "type", "changed", "subfolders" },
                                  QStringLiteral(" in an [[entry]]"));
                SidebarEntry e;
                e.line = lineOf(item);
                e.match = getString(*t, "match").trimmed();
                e.path = getString(*t, "path").trimmed();
                e.search = getString(*t, "search").trimmed();
                e.separator = getBool(*t, "separator");
                if (int(!e.match.isEmpty()) + int(!e.path.isEmpty()) + int(!e.search.isEmpty()) + int(e.separator) != 1)
                    fail(&item, QStringLiteral("an [[entry]] needs one of match = \"…\" (to change an entry), "
                                               "path = \"…\" (to add a folder), search = \"…\" (a saved search) "
                                               "or separator = true (a line)"));
                if (!e.path.isEmpty() && !looksLikeLocation(e.path))
                    fail(t->get("path"), QStringLiteral("path should be a full folder path, such as \"~/Work\""));
                if (!e.search.isEmpty() && !looksLikeLocation(e.search))
                    fail(t->get("search"), QStringLiteral("search should be the full path of the folder to look in, such as \"~/GoogleDrive\""));
                const bool searchKeys = t->get("text") || t->get("type") || t->get("changed") || t->get("subfolders");
                if (searchKeys && e.search.isEmpty())
                    fail(&item, QStringLiteral("text, type, changed and subfolders are for saved searches (search = \"…\")"));
                if (!e.search.isEmpty()) {
                    e.text = getString(*t, "text").trimmed();
                    if (t->get("type")) {
                        e.type = getString(*t, "type").trimmed().toLower();
                        if (!searchTypes().contains(e.type))
                            fail(t->get("type"), QStringLiteral("type should be one of: %1").arg(searchTypes().join(QStringLiteral(", "))));
                    }
                    if (t->get("changed")) {
                        e.changed = getString(*t, "changed").trimmed().toLower();
                        if (!searchChanged().contains(e.changed))
                            fail(t->get("changed"), QStringLiteral("changed should be one of: %1").arg(searchChanged().join(QStringLiteral(", "))));
                    }
                    e.subfolders = t->get("subfolders") ? getBool(*t, "subfolders") : true;
                    if (e.text.isEmpty() && e.type == QLatin1String("any") && e.changed == QLatin1String("any"))
                        fail(&item, QStringLiteral("a saved search needs text, type or changed (for a plain folder, use path)"));
                    if (e.name.isEmpty() && getString(*t, "name").isEmpty())
                        fail(&item, QStringLiteral("a saved search needs a name to show in the sidebar"));
                }
                e.name = getString(*t, "name");
                e.icon = getString(*t, "icon").trimmed();
                e.section = getString(*t, "section").trimmed();
                if (!e.section.isEmpty() && !builtinSections().contains(e.section) && !config.section(e.section))
                    fail(t->get("section"),
                         QStringLiteral("there's no section \"%1\": the built-in ones are places, bookmarks and "
                                        "devices, and new ones need a [[section]] with that id")
                             .arg(e.section));
                e.hidden = getBool(*t, "hidden");
                e.pinned = getBool(*t, "pinned");
                config.entries << e;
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

QByteArray SidebarConfig::templateText()
{
    return QByteArrayLiteral(
        "# Crow Files sidebar. Every line starting with # is a comment; remove\n"
        "# the # in front of an example to use it. Changes apply as you save.\n"
        "# If something here is wrong, Crow Files says which line and keeps the\n"
        "# sidebar as it was.\n"
        "#\n"
        "# Sections: the built-in ones are places, bookmarks and devices. List\n"
        "# them in the order you want; any you leave out follow in that order.\n"
        "# A section with a name gets a header, and clicking a header folds the\n"
        "# section away (Crow Files remembers it).\n"
        "#\n"
        "#   headers = true           # a header on every section\n"
        "#\n"
        "#   [[section]]\n"
        "#   id = \"bookmarks\"\n"
        "#   name = \"Bookmarks\"\n"
        "#\n"
        "#   [[section]]\n"
        "#   id = \"cloud\"             # a new section\n"
        "#   name = \"Cloud\"\n"
        "#\n"
        "#   [[section]]\n"
        "#   id = \"devices\"\n"
        "#   hidden = true            # hide a whole section\n"
        "#\n"
        "# Entries: \"match\" picks an existing one, by its id (home, recent,\n"
        "# starred, network, trash), its folder (\"~/Downloads\") or its name\n"
        "# (\"32 GB Volume\"). Then change its name, icon or section, hide it, or\n"
        "# pin it. Pinned entries come first in their section, in this file's\n"
        "# order. Removing an entry's lines puts it back as it was.\n"
        "#\n"
        "#   [[entry]]\n"
        "#   match = \"trash\"\n"
        "#   name = \"Bin\"\n"
        "#\n"
        "#   [[entry]]\n"
        "#   match = \"recent\"\n"
        "#   hidden = true\n"
        "#\n"
        "#   [[entry]]\n"
        "#   match = \"~/GoogleDrive\"\n"
        "#   section = \"cloud\"\n"
        "#   icon = \"folder-remote\"\n"
        "#\n"
        "# Icons that show in the sidebar: folder, user-home, folder-documents,\n"
        "# folder-download, folder-music, folder-pictures, folder-videos,\n"
        "# document-open-recent, user-bookmarks, starred, user-trash,\n"
        "# network-workgroup, drive-harddisk, image-x-generic, video-x-generic,\n"
        "# audio-x-generic, package-x-generic, application-x-executable,\n"
        "# system-search. Others show as a plain file.\n"
        "#\n"
        "# To add a folder of your own, give its path instead of match:\n"
        "#\n"
        "#   [[entry]]\n"
        "#   path = \"~/GoogleDrive/eBay Photos\"\n"
        "#   name = \"eBay Photos\"\n"
        "#   section = \"cloud\"\n"
        "#   pinned = true\n"
        "#\n"
        "# A saved search: \"search\" is the folder to look in. Clicking it opens\n"
        "# the folder and searches it, with the filters set. Give at least one of:\n"
        "#   text     part of the name (leave it out for any name)\n"
        "#   type     any, folders, documents, illustration, music, pdf, pictures,\n"
        "#            presentations, spreadsheets, text, videos\n"
        "#   changed  any, today, yesterday, week, month, year\n"
        "# subfolders = false looks in the folder itself only.\n"
        "#\n"
        "#   [[entry]]\n"
        "#   search = \"~/GoogleDrive\"\n"
        "#   name = \"Drive photos this week\"\n"
        "#   type = \"pictures\"\n"
        "#   changed = \"week\"\n"
        "#   section = \"cloud\"\n"
        "#\n"
        "# A separator line between entries (pin it to put it in place):\n"
        "#\n"
        "#   [[entry]]\n"
        "#   separator = true\n"
        "#   section = \"places\"\n"
        "#   pinned = true\n");
}

bool sidebarMatches(const QString &match, const SidebarPlace &place)
{
    if (place.location.isEmpty() && place.name.isEmpty())
        return false;
    if (SidebarConfig::builtinIds().contains(match))
        return place.section == QLatin1String("Places") && place.location == builtinLocation(match);
    if (looksLikeLocation(match))
        return !place.location.isEmpty() && normalLocation(match) == normalLocation(place.location);
    return place.name.compare(match, Qt::CaseInsensitive) == 0;
}

QString sidebarMatchKey(const SidebarPlace &place)
{
    if (place.section == QLatin1String("Places"))
        for (const QString &id : SidebarConfig::builtinIds())
            if (place.location == builtinLocation(id))
                return id;
    if (place.location.isEmpty())
        return place.name;
    const QString home = QDir::homePath();
    if (place.location == home)
        return QStringLiteral("~");
    if (place.location.startsWith(home + QLatin1Char('/')))
        return QStringLiteral("~") + place.location.mid(home.size());
    return place.location;
}

// ---- the editor's side of the file -------------------------------------------

QVariantMap SidebarConfig::toMap() const
{
    QVariantList secs;
    for (const SidebarSection &s : sections)
        secs << QVariantMap { { QStringLiteral("id"), s.id }, { QStringLiteral("name"), s.name },
                              { QStringLiteral("hidden"), s.hidden } };
    QVariantList list;
    for (const SidebarEntry &e : entries) {
        QVariantMap m { { QStringLiteral("name"), e.name }, { QStringLiteral("icon"), e.icon },
                        { QStringLiteral("section"), e.section }, { QStringLiteral("hidden"), e.hidden },
                        { QStringLiteral("pinned"), e.pinned } };
        if (!e.match.isEmpty())
            m.insert(QStringLiteral("match"), e.match);
        if (!e.path.isEmpty())
            m.insert(QStringLiteral("path"), e.path);
        if (e.separator)
            m.insert(QStringLiteral("separator"), true);
        if (!e.search.isEmpty()) {
            m.insert(QStringLiteral("search"), e.search);
            m.insert(QStringLiteral("text"), e.text);
            m.insert(QStringLiteral("type"), e.type);
            m.insert(QStringLiteral("changed"), e.changed);
            m.insert(QStringLiteral("subfolders"), e.subfolders);
        }
        list << m;
    }
    return { { QStringLiteral("headers"), headers }, { QStringLiteral("sections"), secs },
             { QStringLiteral("entries"), list } };
}

SidebarConfig SidebarConfig::fromMap(const QVariantMap &map)
{
    SidebarConfig c;
    c.headers = map.value(QStringLiteral("headers")).toBool();
    for (const QVariant &v : map.value(QStringLiteral("sections")).toList()) {
        const QVariantMap m = v.toMap();
        SidebarSection s;
        s.id = m.value(QStringLiteral("id")).toString().trimmed();
        s.name = m.value(QStringLiteral("name")).toString().trimmed();
        s.hidden = m.value(QStringLiteral("hidden")).toBool();
        if (!s.id.isEmpty() && !c.section(s.id))
            c.sections << s;
    }
    for (const QVariant &v : map.value(QStringLiteral("entries")).toList()) {
        const QVariantMap m = v.toMap();
        SidebarEntry e;
        e.match = m.value(QStringLiteral("match")).toString().trimmed();
        e.path = m.value(QStringLiteral("path")).toString().trimmed();
        e.search = m.value(QStringLiteral("search")).toString().trimmed();
        e.separator = m.value(QStringLiteral("separator")).toBool() && e.match.isEmpty() && e.path.isEmpty()
                      && e.search.isEmpty();
        e.name = m.value(QStringLiteral("name")).toString().trimmed();
        e.icon = m.value(QStringLiteral("icon")).toString().trimmed();
        e.section = m.value(QStringLiteral("section")).toString().trimmed();
        e.hidden = m.value(QStringLiteral("hidden")).toBool();
        e.pinned = m.value(QStringLiteral("pinned")).toBool();
        e.text = m.value(QStringLiteral("text")).toString().trimmed();
        const QString type = m.value(QStringLiteral("type")).toString().trimmed();
        if (!type.isEmpty())
            e.type = type;
        const QString changed = m.value(QStringLiteral("changed")).toString().trimmed();
        if (!changed.isEmpty())
            e.changed = changed;
        e.subfolders = m.contains(QStringLiteral("subfolders")) ? m.value(QStringLiteral("subfolders")).toBool() : true;
        c.entries << e;
    }
    return c;
}

namespace {

QByteArray quoted(const QString &text)
{
    QString out;
    for (const QChar c : text) {
        if (c == QLatin1Char('"') || c == QLatin1Char('\\'))
            out += QLatin1Char('\\') + c;
        else if (c == QLatin1Char('\n'))
            out += QStringLiteral("\\n");
        else if (c == QLatin1Char('\t'))
            out += QStringLiteral("\\t");
        else if (c.unicode() < 0x20 || c.unicode() == 0x7f)
            out += QStringLiteral("\\u%1").arg(uint(c.unicode()), 4, 16, QLatin1Char('0'));
        else
            out += c;
    }
    return '"' + out.toUtf8() + '"';
}

} // namespace

QByteArray SidebarConfig::render() const
{
    QByteArray out = QByteArrayLiteral(
        "# Crow Files sidebar, written by the sidebar editor (main menu > Edit\n"
        "# Sidebar...). You can still edit it by hand; the editor rewrites the\n"
        "# whole file when it saves, and keeps the previous one as sidebar.toml.bak.\n"
        "# Delete this file to get the normal sidebar back, with an example file\n"
        "# that explains every setting.\n");
    if (headers)
        out += "\nheaders = true\n";
    for (const SidebarSection &s : sections) {
        out += "\n[[section]]\nid = " + quoted(s.id) + '\n';
        if (!s.name.isEmpty())
            out += "name = " + quoted(s.name) + '\n';
        if (s.hidden)
            out += "hidden = true\n";
    }
    for (const SidebarEntry &e : entries) {
        out += "\n[[entry]]\n";
        if (!e.match.isEmpty())
            out += "match = " + quoted(e.match) + '\n';
        if (!e.path.isEmpty())
            out += "path = " + quoted(e.path) + '\n';
        if (!e.search.isEmpty())
            out += "search = " + quoted(e.search) + '\n';
        if (e.separator)
            out += "separator = true\n";
        if (!e.name.isEmpty() && !e.separator)
            out += "name = " + quoted(e.name) + '\n';
        if (!e.search.isEmpty()) {
            if (!e.text.isEmpty())
                out += "text = " + quoted(e.text) + '\n';
            if (e.type != QLatin1String("any"))
                out += "type = " + quoted(e.type) + '\n';
            if (e.changed != QLatin1String("any"))
                out += "changed = " + quoted(e.changed) + '\n';
            if (!e.subfolders)
                out += "subfolders = false\n";
        }
        if (!e.icon.isEmpty() && !e.separator)
            out += "icon = " + quoted(e.icon) + '\n';
        if (!e.section.isEmpty())
            out += "section = " + quoted(e.section) + '\n';
        if (e.hidden)
            out += "hidden = true\n";
        if (e.pinned)
            out += "pinned = true\n";
    }
    return out;
}

// ---- the shared layer ---------------------------------------------------------

SidebarLayout &SidebarLayout::instance()
{
    static SidebarLayout *layout = [] {
        // CROW_SIDEBAR_FILE: tests point it at a temp file, never the real one.
        const QString override = qEnvironmentVariable("CROW_SIDEBAR_FILE");
        const QString path = override.isEmpty() ? configDir() + QStringLiteral("/sidebar.toml") : override;
        const QString folded = override.isEmpty() ? dataDir() + QStringLiteral("/sidebar-folded")
                                                  : override + QStringLiteral(".folded");
        if (override.isEmpty() && !QFile::exists(path)) {
            // First run: a commented example to edit (it changes nothing).
            QThreadPool::globalInstance()->start([path] {
                QDir().mkpath(QFileInfo(path).absolutePath());
                QSaveFile file(path);
                if (!QFile::exists(path) && file.open(QIODevice::WriteOnly)) {
                    file.write(SidebarConfig::templateText());
                    file.commit();
                }
            });
        }
        return new SidebarLayout(path, folded);
    }();
    return *layout;
}

SidebarLayout::SidebarLayout(const QString &path, const QString &foldedPath, QObject *parent)
    : QObject(parent)
    , m_path(path)
    , m_foldedPath(foldedPath)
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

    // Both are a few lines in the local config and data folders.
    QFile folded(m_foldedPath);
    if (folded.open(QIODevice::ReadOnly | QIODevice::Text))
        for (const QByteArray &line : folded.readAll().split('\n'))
            if (!line.trimmed().isEmpty())
                m_folded.insert(QString::fromUtf8(line.trimmed()));
    load();
    watch();
}

void SidebarLayout::watch()
{
    const QString dir = QFileInfo(m_path).absolutePath();
    if (QDir(dir).exists() && !m_watcher.directories().contains(dir))
        m_watcher.addPath(dir);
    if (QFile::exists(m_path) && !m_watcher.files().contains(m_path))
        m_watcher.addPath(m_path);
}

void SidebarLayout::load()
{
    QFile file(m_path);
    SidebarConfig config;
    if (file.open(QIODevice::ReadOnly)) {
        QString error;
        if (!SidebarConfig::parse(file.read(1024 * 1024), &config, &error)) {
            qCWarning(lcSidebar).noquote() << m_path << error;
            setProblem(QStringLiteral("sidebar.toml %1").arg(error));
            return; // keep the last good sidebar
        }
    }
    setProblem(QString());
    m_config = config;
    ++m_revision;
    Q_EMIT changed();
}

void SidebarLayout::setProblem(const QString &problem)
{
    if (problem == m_problem)
        return;
    m_problem = problem;
    Q_EMIT problemChanged();
}

void SidebarLayout::toggleFolded(const QString &section)
{
    if (!m_folded.remove(section))
        m_folded.insert(section);
    QStringList lines(m_folded.cbegin(), m_folded.cend());
    lines.sort();
    const QString path = m_foldedPath;
    QThreadPool::globalInstance()->start([path, lines] {
        QDir().mkpath(QFileInfo(path).absolutePath());
        QSaveFile file(path);
        if (file.open(QIODevice::WriteOnly)) {
            file.write(lines.join(QLatin1Char('\n')).toUtf8() + '\n');
            file.commit();
        }
    });
    ++m_revision;
    Q_EMIT changed();
}

QObject *SidebarLayout::model(QObject *source)
{
    auto *model = qobject_cast<QAbstractItemModel *>(source);
    if (!model)
        return nullptr;
    return new SidebarModel(model, this);
}

QVariantMap SidebarLayout::draft() const
{
    return m_config.toMap();
}

QVariantList SidebarLayout::arrange(const QVariantMap &draft, QObject *modelObject) const
{
    const SidebarConfig config = SidebarConfig::fromMap(draft);
    auto *model = qobject_cast<SidebarModel *>(modelObject);
    const QList<SidebarSourcePlace> places = model ? model->places() : QList<SidebarSourcePlace>();
    const QList<SidebarRow> rows = arrangeSidebar(config, places, true);

    QVariantList out;
    for (const QString &group : config.sectionOrder()) {
        const SidebarSection *s = config.section(group);
        const QString builtinTitle = SidebarConfig::builtinSectionTitle(group);
        QString title = s && !s->name.isEmpty() ? s->name : builtinTitle;
        if (title.isEmpty())
            title = group.at(0).toUpper() + group.mid(1);
        out << QVariantMap { { QStringLiteral("kind"), QStringLiteral("section") },
                             { QStringLiteral("id"), group },
                             { QStringLiteral("title"), title },
                             { QStringLiteral("name"), s ? s->name : QString() },
                             { QStringLiteral("builtin"), !builtinTitle.isEmpty() },
                             { QStringLiteral("hidden"), s && s->hidden },
                             { QStringLiteral("header"), config.headers || (s && !s->name.isEmpty()) } };
        for (const SidebarRow &row : rows) {
            if (row.group != group)
                continue;
            const SidebarEntry *e = row.entry >= 0 ? &config.entries.at(row.entry) : nullptr;
            QVariantMap m { { QStringLiteral("kind"), QStringLiteral("entry") },
                            { QStringLiteral("entry"), row.entry },
                            { QStringLiteral("section"), group },
                            { QStringLiteral("hidden"), row.hidden },
                            { QStringLiteral("pinned"), e && e->pinned },
                            { QStringLiteral("missing"), row.missing },
                            { QStringLiteral("icon"), e ? e->icon : QString() } };
            QString defaultName, location, iconSource, type, defaultSection;
            if (row.sourceRow >= 0) {
                const SidebarPlace &place = places.at(row.sourceRow).place;
                type = QStringLiteral("place");
                defaultName = place.name;
                location = place.location;
                defaultSection = place.section.toLower();
                m.insert(QStringLiteral("match"), sidebarMatchKey(place));
                if (model) {
                    // The place's own icon, from omanta's model.
                    const QHash<int, QByteArray> names = model->roleNames();
                    for (int i = 0; i < model->rowCount(); ++i) {
                        const QModelIndex idx = model->index(i, 0);
                        if (idx.data(SidebarModel::SourceRowRole).toInt() == row.sourceRow) {
                            iconSource = idx.data(names.key("iconSource")).toString();
                            break;
                        }
                    }
                }
            } else if (e && !e->search.isEmpty()) {
                type = QStringLiteral("search");
                location = normalLocation(e->search);
                iconSource = iconUrl(QStringLiteral("system-search-symbolic,system-search"));
                m.insert(QStringLiteral("search"), QVariantMap { { QStringLiteral("folder"), e->search },
                                                                 { QStringLiteral("text"), e->text },
                                                                 { QStringLiteral("type"), e->type },
                                                                 { QStringLiteral("changed"), e->changed },
                                                                 { QStringLiteral("subfolders"), e->subfolders } });
            } else if (e && e->separator) {
                type = QStringLiteral("separator");
                defaultName = QStringLiteral("Separator line");
            } else if (e && !e->path.isEmpty()) {
                type = QStringLiteral("folder");
                location = normalLocation(e->path);
                defaultName = QFileInfo(location).fileName();
                iconSource = iconUrl(QStringLiteral("folder-symbolic,folder"));
            } else if (e) {
                type = QStringLiteral("place");
                defaultName = e->match;
                m.insert(QStringLiteral("match"), e->match);
                iconSource = iconUrl(QStringLiteral("folder-symbolic,folder"));
            }
            if (e && !e->icon.isEmpty() && !e->separator)
                iconSource = iconUrl(e->icon);
            m.insert(QStringLiteral("type"), type);
            m.insert(QStringLiteral("defaultName"), defaultName);
            m.insert(QStringLiteral("name"), e && !e->name.isEmpty() && !e->separator ? e->name : defaultName);
            m.insert(QStringLiteral("location"), location);
            m.insert(QStringLiteral("iconSource"), iconSource);
            m.insert(QStringLiteral("defaultSection"), defaultSection);
            out << m;
        }
    }
    return out;
}

QString SidebarLayout::save(const QVariantMap &draft)
{
    const SidebarConfig config = SidebarConfig::fromMap(draft);
    const QByteArray text = config.render();
    SidebarConfig check;
    QString error;
    if (!SidebarConfig::parse(text, &check, &error))
        return QStringLiteral("Couldn't save: %1").arg(error);

    // A few kB to the local config folder.
    QDir().mkpath(QFileInfo(m_path).absolutePath());
    if (QFile::exists(m_path)) {
        const QString backup = m_path + QStringLiteral(".bak");
        QFile::remove(backup);
        QFile::copy(m_path, backup);
    }
    QSaveFile file(m_path);
    if (!file.open(QIODevice::WriteOnly) || file.write(text) != text.size() || !file.commit())
        return QStringLiteral("Couldn't write %1: %2").arg(m_path, file.errorString());
    load(); // at once, not after the file watcher's pause
    watch();
    return {};
}

// ---- the model ------------------------------------------------------------------

SidebarModel::SidebarModel(QAbstractItemModel *source, SidebarLayout *layout)
    : QAbstractListModel(source)
    , m_source(source)
    , m_layout(layout)
{
    const QHash<int, QByteArray> names = source->roleNames();
    for (auto it = names.cbegin(); it != names.cend(); ++it)
        m_sourceRoles.insert(it.value(), it.key());

    // Every change is laid out at once, as moves where rows only moved, so a
    // bookmark being dragged into a new place keeps its delegate.
    const auto again = [this] { relayout(); };
    connect(source, &QAbstractItemModel::rowsInserted, this, again);
    connect(source, &QAbstractItemModel::rowsRemoved, this, again);
    connect(source, &QAbstractItemModel::rowsMoved, this, again);
    connect(source, &QAbstractItemModel::modelReset, this, again);
    connect(source, &QAbstractItemModel::layoutChanged, this, again);
    connect(source, &QAbstractItemModel::dataChanged, this, again);
    connect(layout, &SidebarLayout::changed, this, again);
    m_rows = build();
}

QString SidebarModel::role(int sourceRow, const char *name) const
{
    const int r = m_sourceRoles.value(QByteArray(name), -1);
    if (r < 0 || !m_source)
        return {};
    return m_source->index(sourceRow, 0).data(r).toString();
}

QList<SidebarSourcePlace> SidebarModel::places() const
{
    QList<SidebarSourcePlace> out;
    const int count = m_source ? m_source->rowCount() : 0;
    const int placeholderRole = m_sourceRoles.value("placeholder", -1);
    for (int r = 0; r < count; ++r) {
        SidebarSourcePlace p;
        p.place = { role(r, "name"), role(r, "location"), role(r, "section") };
        p.placeholder = placeholderRole >= 0 && m_source->index(r, 0).data(placeholderRole).toBool();
        out << p;
    }
    return out;
}

QList<SidebarModel::Row> SidebarModel::build() const
{
    return arrangeSidebar(m_layout->config(), places(), false);
}

QList<SidebarRow> arrangeSidebar(const SidebarConfig &config, const QList<SidebarSourcePlace> &places, bool all)
{
    const QStringList order = config.sectionOrder();
    QHash<QString, QList<SidebarRow>> groups;
    QHash<QString, int> keys;
    QSet<int> used;

    const auto addRow = [&](SidebarRow row) {
        const int n = keys[row.key]++;
        if (n > 0)
            row.key += QStringLiteral("#%1").arg(n);
        groups[row.group] << row;
    };

    for (int r = 0; r < places.size(); ++r) {
        const SidebarPlace &place = places.at(r).place;
        SidebarRow row;
        row.sourceRow = r;
        row.key = place.section + QLatin1Char('|') + place.location + QLatin1Char('|') + place.name;
        row.group = place.section.toLower();
        if (places.at(r).placeholder) {
            if (all)
                continue; // the drag-time "New Bookmark" row: nothing to edit
        } else {
            for (int i = 0; i < config.entries.size(); ++i) {
                const SidebarEntry &e = config.entries.at(i);
                if (!e.match.isEmpty() && sidebarMatches(e.match, place)) {
                    row.entry = i;
                    used.insert(i);
                    break;
                }
            }
        }
        if (row.entry >= 0) {
            const SidebarEntry &e = config.entries.at(row.entry);
            if (e.hidden && !all)
                continue;
            row.hidden = e.hidden;
            if (!e.section.isEmpty())
                row.group = e.section;
        }
        addRow(row);
    }
    for (int i = 0; i < config.entries.size(); ++i) {
        const SidebarEntry &e = config.entries.at(i);
        const bool own = !e.path.isEmpty() || !e.search.isEmpty() || e.separator;
        const bool missing = all && !own && !used.contains(i);
        if ((!own && !missing) || (e.hidden && !all))
            continue;
        SidebarRow row;
        row.entry = i;
        row.hidden = e.hidden;
        row.missing = missing;
        row.key = missing ? QStringLiteral("missing|") + e.match
                : e.separator ? QStringLiteral("separator|")   // several: told apart by addRow
                : e.search.isEmpty() ? QStringLiteral("custom|") + normalLocation(e.path)
                                     : QStringLiteral("search|") + normalLocation(e.search) + QLatin1Char('|') + e.name;
        row.group = e.section.isEmpty() ? QStringLiteral("places") : e.section;
        addRow(row);
    }

    QList<SidebarRow> rows;
    for (const QString &group : order) {
        const SidebarSection *s = config.section(group);
        if (s && s->hidden && !all)
            continue;
        QList<SidebarRow> list = groups.value(group);
        // Pinned first, in the file's order; the rest keep omanta's order,
        // the owner's own folders after them.
        const auto pinned = [&](const SidebarRow &r) { return r.entry >= 0 && config.entries.at(r.entry).pinned; };
        std::stable_sort(list.begin(), list.end(), [&](const SidebarRow &a, const SidebarRow &b) {
            const bool pa = pinned(a), pb = pinned(b);
            if (pa != pb)
                return pa;
            if (pa)
                return a.entry < b.entry;
            const bool ca = a.sourceRow < 0, cb = b.sourceRow < 0;
            if (ca != cb)
                return cb;
            return false;
        });
        rows << list;
    }
    return rows;
}

void SidebarModel::relayout()
{
    const QList<Row> fresh = build();
    QSet<QString> freshKeys;
    for (const Row &r : fresh)
        freshKeys.insert(r.key);

    // Rows that went.
    for (int i = int(m_rows.size()) - 1; i >= 0; --i) {
        if (!freshKeys.contains(m_rows.at(i).key)) {
            beginRemoveRows({}, i, i);
            m_rows.removeAt(i);
            endRemoveRows();
        }
    }
    // Then, slot by slot: already there, moved up from further down, or new.
    for (int i = 0; i < fresh.size(); ++i) {
        const Row &want = fresh.at(i);
        if (i < m_rows.size() && m_rows.at(i).key == want.key) {
            m_rows[i] = want;
            continue;
        }
        int from = -1;
        for (int j = i + 1; j < m_rows.size(); ++j)
            if (m_rows.at(j).key == want.key) {
                from = j;
                break;
            }
        if (from >= 0) {
            beginMoveRows({}, from, from, {}, i);
            m_rows.move(from, i);
            endMoveRows();
            m_rows[i] = want;
        } else {
            beginInsertRows({}, i, i);
            m_rows.insert(i, want);
            endInsertRows();
        }
    }
    ++m_revision;
    Q_EMIT revisionChanged();
    if (!m_rows.isEmpty())
        Q_EMIT dataChanged(index(0), index(int(m_rows.size()) - 1));
}

int SidebarModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_rows.size());
}

QVariant SidebarModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_rows.size())
        return {};
    const Row &row = m_rows.at(index.row());
    const SidebarEntry *entry = row.entry >= 0 && row.entry < m_layout->config().entries.size()
                                    ? &m_layout->config().entries.at(row.entry) : nullptr;
    switch (role) {
    case SourceRowRole: return row.sourceRow;
    case GroupRole: return row.group;
    case FoldedRole: return sectionInfo(row.group).value(QStringLiteral("folded")).toBool();
    case CustomRole: return row.sourceRow < 0;
    case SeparatorRole: return row.sourceRow < 0 && entry && entry->separator;
    case SearchRole:
        if (!entry || entry->search.isEmpty() || row.sourceRow >= 0)
            return QVariantMap();
        return QVariantMap { { QStringLiteral("folder"), normalLocation(entry->search) },
                             { QStringLiteral("text"), entry->text },
                             { QStringLiteral("type"), entry->type },
                             { QStringLiteral("changed"), entry->changed },
                             { QStringLiteral("subfolders"), entry->subfolders } };
    default: break;
    }
    const QByteArray name = m_sourceRoles.key(role);
    if (entry && !entry->separator && name == "name" && !entry->name.isEmpty())
        return entry->name;
    if (entry && !entry->separator && name == "iconSource" && !entry->icon.isEmpty())
        return iconUrl(entry->icon);
    if (row.sourceRow >= 0)
        return m_source ? m_source->index(row.sourceRow, 0).data(role) : QVariant();

    // The owner's own folder, saved search or separator line.
    if (!entry)
        return {};
    if (entry->separator) {
        if (name == "section")
            return QStringLiteral("Custom");
        if (name == "mountable" || name == "ejectable" || name == "placeholder")
            return false;
        return name == "name" || name == "location" || name == "iconSource" ? QVariant(QString()) : QVariant();
    }
    if (name == "name")
        return entry->name.isEmpty() ? QFileInfo(normalLocation(entry->path)).fileName() : entry->name;
    const bool search = !entry->search.isEmpty();
    if (name == "location")
        return normalLocation(search ? entry->search : entry->path);
    if (name == "iconSource")
        return iconUrl(search ? QStringLiteral("system-search-symbolic,system-search") : QStringLiteral("folder-symbolic,folder"));
    if (name == "section")
        return QStringLiteral("Custom");
    if (name == "mountable" || name == "ejectable" || name == "placeholder")
        return false;
    return {};
}

QHash<int, QByteArray> SidebarModel::roleNames() const
{
    QHash<int, QByteArray> names = m_source ? m_source->roleNames() : QHash<int, QByteArray>();
    names.insert(SourceRowRole, "sourceRow");
    names.insert(GroupRole, "group");
    names.insert(FoldedRole, "folded");
    names.insert(CustomRole, "custom");
    names.insert(SearchRole, "search");
    names.insert(SeparatorRole, "separator");
    return names;
}

QVariantMap SidebarModel::sectionInfo(const QString &group) const
{
    const SidebarConfig &config = m_layout->config();
    const SidebarSection *s = config.section(group);
    QString title = s && !s->name.isEmpty() ? s->name : SidebarConfig::builtinSectionTitle(group);
    if (title.isEmpty() && !group.isEmpty())
        title = group.at(0).toUpper() + group.mid(1);
    const bool header = config.headers || (s && !s->name.isEmpty());
    return {
        { QStringLiteral("title"), title },
        { QStringLiteral("header"), header },
        { QStringLiteral("folded"), header && m_layout->isFolded(group) },
        { QStringLiteral("first"), !m_rows.isEmpty() && m_rows.first().group == group },
    };
}

void SidebarModel::toggleFolded(const QString &group)
{
    m_layout->toggleFolded(group);
}

int SidebarModel::rowForLocation(const QString &location) const
{
    if (location.isEmpty())
        return -1;
    for (int i = 0; i < m_rows.size(); ++i)
        if (data(index(i), m_sourceRoles.value("location", -1)).toString() == location)
            return i;
    return -1;
}

} // namespace crow
