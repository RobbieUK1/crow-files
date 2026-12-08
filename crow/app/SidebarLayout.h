#pragma once

// crow-files: ~/.config/crow-files/sidebar.toml, the sidebar layer (spec:
// "Sidebar"), phase 5 step 1.
//
// omanta's PlacesModel keeps building its rows as it always has (fixed
// places, GTK bookmarks, devices). SidebarModel sits between it and the
// ListView and decides, from sidebar.toml, which rows show, under what name
// and icon, in which section and in what order, and adds the owner's own
// folder entries. Every row still knows its row in PlacesModel
// (`sourceRow`), so mounting, ejecting and bookmark reordering keep going
// through omanta's code unchanged.
//
//   headers = true            # a header on every section (default: only named ones)
//
//   [[section]]               # sections in the order shown
//   id = "places"             # built-in: places, bookmarks, devices; or a new one
//   name = "Places"           # header text; a header can be clicked to fold
//   hidden = false
//
//   [[entry]]                 # change an entry...
//   match = "trash"           # home, recent, starred, network, trash, a path, or a name
//   name = "Bin"
//   icon = "user-trash"
//   section = "places"
//   hidden = false
//   pinned = true             # pinned entries come first, in this file's order
//
//   [[entry]]                 # ...or add a folder
//   path = "~/GoogleDrive/eBay Photos"
//   name = "eBay Photos"
//   section = "cloud"
//
//   [[entry]]                 # ...or a saved search (phase 5 step 2)
//   search = "~/GoogleDrive"  # the folder it looks in
//   name = "Drive photos this week"
//   text = ""                 # part of the name; empty = any name
//   type = "pictures"         # omanta's search types
//   changed = "week"          # today, yesterday, week, month, year
//   subfolders = true         # look in folders inside it too (the default)
//
//   [[entry]]                 # ...or a separator line
//   separator = true
//   section = "places"
//   pinned = true             # where it goes, like any entry

#include <QAbstractListModel>
#include <QFileSystemWatcher>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariantMap>

namespace crow {

struct SidebarSection
{
    QString id;
    QString name;
    bool hidden = false;
    int line = 0;
};

struct SidebarEntry
{
    QString match; // changes an existing entry
    QString path;  // or adds a folder
    QString search; // or a saved search in this folder
    bool separator = false; // or a line between entries
    QString text;
    QString type = QStringLiteral("any");
    QString changed = QStringLiteral("any");
    bool subfolders = true;
    QString name;
    QString icon;
    QString section;
    bool hidden = false;
    bool pinned = false;
    int line = 0;
};

struct SidebarConfig
{
    bool headers = false;
    QList<SidebarSection> sections; // as listed
    QList<SidebarEntry> entries;

    static const QStringList &builtinSections();        // places, bookmarks, devices
    static QString builtinSectionTitle(const QString &id); // "Places"…
    static const QStringList &builtinIds();             // home, recent, starred, network, trash
    static const QStringList &searchTypes();            // as omanta's SearchModel::typeFilters()
    static const QStringList &searchChanged();          // as its date ranges
    // The section ids in the order shown: listed ones, then the built-ins
    // the file leaves out, in omanta's order.
    QStringList sectionOrder() const;
    const SidebarSection *section(const QString &id) const;

    static bool parse(const QByteArray &text, SidebarConfig *out, QString *error);
    static QByteArray templateText();

    // The editor (phase 5 step 3): the file as plain maps, and back.
    //   { headers, sections: [{id, name, hidden}], entries: [{match | path |
    //     search | separator, name, icon, section, hidden, pinned, text,
    //     type, changed, subfolders}] }
    QVariantMap toMap() const;
    static SidebarConfig fromMap(const QVariantMap &map);
    QByteArray render() const; // the whole file, a short explanation on top
};

// One row of omanta's sidebar, as far as matching goes.
struct SidebarPlace
{
    QString name;
    QString location;
    QString section; // omanta's: "Places", "Bookmarks", "Devices"
};

// Does `entry.match` pick out this place?
bool sidebarMatches(const QString &match, const SidebarPlace &place);

// What a sidebar.toml entry would use to match this place: its built-in id,
// its folder ("~/x"), or (a device with no folder yet) its name.
QString sidebarMatchKey(const SidebarPlace &place);

// The sidebar laid out from a config, as rows. With `all`, also what the
// editor needs: hidden entries and sections (flagged), and entries that
// match nothing right now (`missing`, e.g. a drive that isn't plugged in).
struct SidebarRow
{
    QString key;
    int sourceRow = -1;
    int entry = -1;
    QString group;
    bool hidden = false;
    bool missing = false;
};
struct SidebarSourcePlace
{
    SidebarPlace place;
    bool placeholder = false;
};
QList<SidebarRow> arrangeSidebar(const SidebarConfig &config, const QList<SidebarSourcePlace> &places, bool all);

// The file and folded sections, shared by every window.
class SidebarLayout : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString problem READ problem NOTIFY problemChanged)
    Q_PROPERTY(int revision READ revision NOTIFY changed)

public:
    static SidebarLayout &instance();
    // For tests: another file, and its own folded-sections file.
    SidebarLayout(const QString &path, const QString &foldedPath, QObject *parent = nullptr);

    QString problem() const { return m_problem; }
    int revision() const { return m_revision; }
    const SidebarConfig &config() const { return m_config; }
    QString path() const { return m_path; }

    bool isFolded(const QString &section) const { return m_folded.contains(section); }
    Q_INVOKABLE void toggleFolded(const QString &section);

    // A SidebarModel over `source` (omanta's PlacesModel), owned by it.
    Q_INVOKABLE QObject *model(QObject *source);

    // ---- The editor.
    // The file as it is now (SidebarConfig::toMap).
    Q_INVOKABLE QVariantMap draft() const;
    // The sidebar a draft makes over `model` (a SidebarModel's places), for
    // the editor: [{ kind: "section", id, title, name, builtin, hidden,
    // header }, { kind: "entry", entry (index in draft.entries, or -1),
    // match, type: "place" | "folder" | "search" | "separator", name, defaultName,
    // icon, iconSource, location, section, hidden, pinned, missing, search }].
    // Every section is listed, hidden and empty ones too.
    Q_INVOKABLE QVariantList arrange(const QVariantMap &draft, QObject *model) const;
    // Writes the draft to sidebar.toml (the old file kept as sidebar.toml.bak).
    // "" or what went wrong.
    Q_INVOKABLE QString save(const QVariantMap &draft);

Q_SIGNALS:
    void problemChanged();
    void changed();

private:
    void load();
    void watch();
    void setProblem(const QString &problem);

    QString m_path;
    QString m_foldedPath;
    SidebarConfig m_config;
    QString m_problem;
    QSet<QString> m_folded;
    QFileSystemWatcher m_watcher;
    QTimer m_reloadTimer;
    int m_revision = 0;
};

class SidebarModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(int revision READ revision NOTIFY revisionChanged)

public:
    // Extra roles; the source's own roles keep their numbers and names.
    enum Roles {
        SourceRowRole = Qt::UserRole + 100, // row in PlacesModel, -1 for the owner's own entries
        GroupRole,       // the section id shown under: "places", "cloud"…
        FoldedRole,      // its section is folded away
        CustomRole,      // one of sidebar.toml's own folders
        SearchRole,      // a saved search: { folder, text, type, changed, subfolders }, else {}
        SeparatorRole,   // a separator line, not a place
    };

    SidebarModel(QAbstractItemModel *source, SidebarLayout *layout);

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int revision() const { return m_revision; }

    // For the section header: { title, header, folded, first }.
    Q_INVOKABLE QVariantMap sectionInfo(const QString &group) const;
    Q_INVOKABLE void toggleFolded(const QString &group);
    Q_INVOKABLE int rowForLocation(const QString &location) const;

Q_SIGNALS:
    void revisionChanged();

private:
    using Row = SidebarRow; // entry: index into config().entries that changes or adds it
    QList<Row> build() const;
public:
    QList<SidebarSourcePlace> places() const;
private:
    void relayout();
    QString role(int sourceRow, const char *name) const;

    QPointer<QAbstractItemModel> m_source;
    SidebarLayout *m_layout;
    QHash<QByteArray, int> m_sourceRoles;
    QList<Row> m_rows;
    int m_revision = 0;
};

} // namespace crow
