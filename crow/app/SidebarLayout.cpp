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
                rejectUnknownKeys(*t, { "match", "path", "name", "icon", "section", "hidden", "pinned" },
                                  QStringLiteral(" in an [[entry]]"));
                SidebarEntry e;
                e.line = lineOf(item);
                e.match = getString(*t, "match").trimmed();
                e.path = getString(*t, "path").trimmed();
                if (e.match.isEmpty() == e.path.isEmpty())
                    fail(&item, QStringLiteral("an [[entry]] needs either match = \"…\" (to change an entry) "
                                               "or path = \"…\" (to add a folder), not both"));
                if (!e.path.isEmpty() && !looksLikeLocation(e.path))
                    fail(t->get("path"), QStringLiteral("path should be a full folder path, such as \"~/Work\""));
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
        "# To add a folder of your own, give its path instead of match:\n"
        "#\n"
        "#   [[entry]]\n"
        "#   path = \"~/GoogleDrive/eBay Photos\"\n"
        "#   name = \"eBay Photos\"\n"
        "#   section = \"cloud\"\n"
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

QList<SidebarModel::Row> SidebarModel::build() const
{
    const SidebarConfig &config = m_layout->config();
    const QStringList order = config.sectionOrder();
    QHash<QString, QList<Row>> groups;
    QHash<QString, int> keys;

    const auto addRow = [&](Row row) {
        const int n = keys[row.key]++;
        if (n > 0)
            row.key += QStringLiteral("#%1").arg(n);
        groups[row.group] << row;
    };

    const int count = m_source ? m_source->rowCount() : 0;
    const int placeholderRole = m_sourceRoles.value("placeholder", -1);
    for (int r = 0; r < count; ++r) {
        SidebarPlace place { role(r, "name"), role(r, "location"), role(r, "section") };
        const bool placeholder = placeholderRole >= 0 && m_source->index(r, 0).data(placeholderRole).toBool();
        Row row;
        row.sourceRow = r;
        row.key = place.section + QLatin1Char('|') + place.location + QLatin1Char('|') + place.name;
        row.group = place.section.toLower();
        if (!placeholder) {
            for (int i = 0; i < config.entries.size(); ++i) {
                const SidebarEntry &e = config.entries.at(i);
                if (!e.match.isEmpty() && sidebarMatches(e.match, place)) {
                    row.entry = i;
                    break;
                }
            }
        }
        if (row.entry >= 0) {
            const SidebarEntry &e = config.entries.at(row.entry);
            if (e.hidden)
                continue;
            if (!e.section.isEmpty())
                row.group = e.section;
        }
        addRow(row);
    }
    for (int i = 0; i < config.entries.size(); ++i) {
        const SidebarEntry &e = config.entries.at(i);
        if (e.path.isEmpty() || e.hidden)
            continue;
        Row row;
        row.entry = i;
        row.key = QStringLiteral("custom|") + normalLocation(e.path);
        row.group = e.section.isEmpty() ? QStringLiteral("places") : e.section;
        addRow(row);
    }

    QList<Row> rows;
    for (const QString &group : order) {
        const SidebarSection *s = config.section(group);
        if (s && s->hidden)
            continue;
        QList<Row> list = groups.value(group);
        // Pinned first, in the file's order; the rest keep omanta's order,
        // the owner's own folders after them.
        const auto pinned = [&](const Row &r) { return r.entry >= 0 && config.entries.at(r.entry).pinned; };
        std::stable_sort(list.begin(), list.end(), [&](const Row &a, const Row &b) {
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
    default: break;
    }
    const QByteArray name = m_sourceRoles.key(role);
    if (entry && name == "name" && !entry->name.isEmpty())
        return entry->name;
    if (entry && name == "iconSource" && !entry->icon.isEmpty())
        return iconUrl(entry->icon);
    if (row.sourceRow >= 0)
        return m_source ? m_source->index(row.sourceRow, 0).data(role) : QVariant();

    // The owner's own folder.
    if (!entry)
        return {};
    if (name == "name")
        return entry->name.isEmpty() ? QFileInfo(normalLocation(entry->path)).fileName() : entry->name;
    if (name == "location")
        return normalLocation(entry->path);
    if (name == "iconSource")
        return iconUrl(QStringLiteral("folder-symbolic,folder"));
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
