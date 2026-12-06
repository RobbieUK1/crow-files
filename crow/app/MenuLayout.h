#pragma once

// crow-files: ~/.config/crow-files/menus.toml, the menu layer (spec:
// "Context menus").
//
// omanta's menus keep every item they have, with their own logic (when
// they're greyed out, what they do). This decides, each time a menu opens,
// which of them show, in what order, under what name and icon, inside
// which submenu, with which separators, and adds the owner's own commands
// and omanta's action files where the file puts them.
//
// Menus: "file" (the selection holds files), "folder" (only folders),
// "empty" (right-click on empty space), "sidebar" (a sidebar entry) and
// "tab" (a tab in the strip). Each starts from omanta's own order (the tab
// menu is the fork's own; omanta has none). In the sidebar and tab menus the
// one "selected" item is the entry's or tab's folder. In menus.toml a menu is either
//   - layout = "changes" (the default): entries change built-in items where
//     they are (label, icon, hidden, when), move them (before / after), or
//     add new entries (at the end, or before / after an item); or
//   - layout = "full": the list is the whole menu, in order. Built-in items
//     it leaves out are added at the end, so none ever vanishes unnoticed;
//     to remove one, list it with hidden = true.
//
// QML asks layout(menu, context) when the menu opens and gets back plain
// entries to arrange; run(key, context) runs one of the owner's commands.
// Nothing here touches the selected files: types come from the listing.

#include "LocationDetector.h"

#include <QElapsedTimer>
#include <QFileSystemWatcher>
#include <QHash>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

#include <optional>

namespace crow {

struct MenuWhen
{
    QStringList mime;       // globs: "image/*"
    QStringList extensions; // "jpg" or ".jpg", any case
    QStringList paths;      // globs: "~/Pictures/**", "*/Invoices/*"
    QStringList locations;  // "local", "nas", "drive"
    QString selection;      // "none", "one", "many", "any", "3", ">=2", "<=5"
    QString kind;           // "file", "folder", "any"
    QStringList programs;   // "requires": programs that must be installed
    QStringList sections;   // sidebar only: "places", "bookmarks", "devices", "network"
    bool isEmpty() const
    {
        return mime.isEmpty() && extensions.isEmpty() && paths.isEmpty() && locations.isEmpty()
            && selection.isEmpty() && kind.isEmpty() && programs.isEmpty() && sections.isEmpty();
    }
};

struct MenuEntry
{
    enum Type { Builtin, Separator, Submenu, Command, Action, Actions };
    Type type = Builtin;
    QString id;      // built-in id, action id, or the command's own id
    QString label;   // "" = keep (built-in) / required (command, submenu)
    QString icon;
    bool hidden = false;
    std::optional<MenuWhen> when;
    QString before, after; // place relative to a built-in or entry id
    // Commands.
    QString command;
    bool terminal = false;
    bool confirm = false;
    bool refresh = false;
    bool each = false;
    QList<MenuEntry> children; // submenus
    int line = 0;
};

struct MenuSpec
{
    bool full = false;
    QList<MenuEntry> entries;
};

struct MenuConfig
{
    QHash<QString, MenuSpec> menus; // by menu name

    static const QStringList &menuNames();
    static const QStringList &sidebarSections(); // as the sidebar names them
    // The built-in ids of a menu, in omanta's order; "|" marks a separator,
    // "actions" omanta's action files.
    static QStringList defaultOrder(const QString &menu);
    static bool isBuiltin(const QString &menu, const QString &id);

    // A menu's working order (see MenuLayout::layout).
    struct OrderNode
    {
        QString id;                       // built-in id, "|", "actions", or "" for a config entry
        const MenuEntry *entry = nullptr; // override (built-in) or the entry itself
        QString key;
        bool moved = false;               // a built-in now in a submenu: only an anchor here
    };
    static QList<OrderNode> orderFor(const QString &menu, const MenuSpec &spec);

    static bool parse(const QByteArray &text, MenuConfig *out, QString *error);
    static QByteArray referenceText(); // the comment block that explains the file
    static QByteArray templateText();  // that, plus commented examples

    // The editor (phase 4 step 3).
    static QString builtinLabel(const QString &menu, const QString &id);
    QByteArray render() const; // the whole file, comments explaining it on top
    static QVariantMap toMap(const QString &menu, const MenuEntry &e, const QHash<QString, QString> &actionNames);
    static MenuEntry fromMap(const QVariantMap &map);
};

// What a menu is opened on: the selected items (or none) and the folder.
struct MenuContext
{
    struct Item
    {
        QString path;
        bool isDir = false;
        QString contentType;
        QString github; // in ~/GitHub: "standin", "project" or "" (GithubFeature)
    };
    QList<Item> items;
    QString folder;
    QString section; // the sidebar entry's section ("Bookmarks"…)
    QString input;   // what the owner typed, for an entry that asks (GitHub's Rename…)
    static MenuContext fromVariant(const QVariantMap &map);
};

class MenuLayout : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString problem READ problem NOTIFY problemChanged)

public:
    static MenuLayout &instance();
    // For tests: a separate instance on another file.
    explicit MenuLayout(const QString &path, QObject *parent = nullptr);

    QString problem() const { return m_problem; }
    QString path() const { return m_path; }
    const MenuConfig &config() const { return m_config; }

    // "file", "folder" or "empty", from what's selected.
    Q_INVOKABLE QString menuFor(const QVariantMap &context) const;

    // The menu's entries for this context, in order, each a map:
    //   { type: "builtin", id, label?, icon? }
    //   { type: "separator" }
    //   { type: "submenu", label, icon?, children: [...] }
    //   { type: "command", key, label, icon?, confirm, count }
    //   { type: "action", id }        one of omanta's action files
    //   { type: "actions" }           the rest of them
    // Hidden items and ones whose conditions don't match are left out.
    Q_INVOKABLE QVariantList layout(const QString &menu, const QVariantMap &context);
    QVariantList layout(const QString &menu, const MenuContext &context);

    // Runs one of the owner's commands (key from layout()). Returns "" when
    // started, or what went wrong.
    Q_INVOKABLE QString run(const QString &key, const QVariantMap &context);
    QString run(const QString &key, const MenuContext &context);

    // The processes run() would start, for tests: argv per process.
    QList<QStringList> invocations(const QString &key, const MenuContext &context) const;

    // ---- The editor. Entries are maps: { type, id, label, defaultLabel, icon,
    // hidden, when: {mime, extension, path, location, selection, kind,
    // requires, section}, command, terminal, confirm, refresh, each,
    // children }. `actions` is UserActions.installedActions().
    // The menu as the editor shows it: every built-in item listed (hidden
    // ones too), each action file as an item, in the menu's current order.
    Q_INVOKABLE QVariantList editable(const QString &menu, const QVariantList &actions);
    Q_INVOKABLE QVariantList defaults(const QString &menu, const QVariantList &actions);
    // The list with one built-in item back as omanta has it, in its place.
    Q_INVOKABLE QVariantList resetItem(const QString &menu, const QVariantList &entries, const QString &id);
    // Sample selections to preview with: [{label, context}].
    Q_INVOKABLE QVariantList samples(const QString &menu, const QVariantMap &current);
    // What the menu would show for `context` with these entries, labels
    // filled in; built-ins that depend on more than the sample have
    // sometimes = true, commands say what they would run ("runs").
    Q_INVOKABLE QVariantList preview(const QString &menu, const QVariantList &entries, const QVariantMap &context,
                                     const QVariantList &actions);
    // Writes the menu (as layout = "full") to menus.toml, the rest as it
    // was; the old file stays as menus.toml.bak. "" or what went wrong.
    Q_INVOKABLE QString save(const QString &menu, const QVariantList &entries);

    // For tests: classify locations from made-up mount tables.
    void setDetectorForTesting(const LocationDetector &detector);

Q_SIGNALS:
    void problemChanged();
    void changed();
    // A command with refresh = true finished: QML reloads the folder.
    void commandFinished(const QString &folder, bool refresh);

private:
    MenuLayout(const MenuConfig &config, const LocationDetector &detector); // in memory, for previews
    QVariantList editableFor(const QString &menu, const MenuSpec &spec, const QVariantList &actions);
    void load();
    void watch();
    void setProblem(const QString &problem);
    const LocationDetector &detector();
    const MenuEntry *findCommand(const QString &key) const;
    QList<MenuContext::Item> matching(const MenuWhen &when, const MenuContext &context, bool *shown);
    QVariantList resolve(const QString &menu, const MenuEntry &entry, const MenuContext &context, const QString &key);

    QString m_path;
    MenuConfig m_config;
    QString m_problem;
    QFileSystemWatcher m_watcher;
    QTimer m_reloadTimer;
    LocationDetector m_detector;
    QElapsedTimer m_detectorAge;
    bool m_fixedDetector = false;
    QHash<QString, bool> m_installed; // requires, checked once per open
};

} // namespace crow
