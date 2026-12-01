pragma Singleton

import QtQuick
import QtQuick.Controls
import Omanta.Runtime

// crow-files: arranges an omanta menu by ~/.config/crow-files/menus.toml
// (crow/app/MenuLayout; spec: "Context menus").
//
// omanta's items stay exactly as omanta declares them — what they do and
// when they're greyed out is untouched. Each built-in item carries
// objectName "crow:<id>". When the menu opens, arrange() takes every item
// out and puts back, in the configured order, the ones that should show:
// hidden items are set aside (not destroyed), so taking a line out of
// menus.toml brings the original item straight back. Separators, the
// owner's own commands and submenus are made fresh on each open.
//
// Labels: a built-in item's text reads CrowMenus.label(menu, id, its own
// text), so a renamed item keeps omanta's text (and its Star/Unstar-style
// changes) whenever no new name is set.
QtObject {
    id: crowMenus

    readonly property QtObject engine: Platform.crowMenus

    readonly property Component separatorComponent: Component { MenuSeparator {} }
    readonly property Component itemComponent: Component { MenuItem {} }
    readonly property Component menuComponent: Component { Menu {} }

    function label(menu, id, fallback) {
        const labels = menu ? menu.crowLabels : null;
        return labels && labels[id] !== undefined ? labels[id] : fallback;
    }

    function crowId(item) {
        if (!item)
            return "";
        const name = item.objectName !== "" ? item.objectName
                   : item.subMenu ? item.subMenu.objectName : "";
        return name.startsWith("crow:") ? name.substring(5) : "";
    }

    function actionId(item) {
        return item && item.modelData && item.modelData.id !== undefined
               && typeof item.modelData.label === "string" ? item.modelData.id : "";
    }

    // menu: the Menu (with `property var crowState`, `property var crowLabels`)
    // menuName: "file" / "folder" / "empty"
    // context: { folder, items: [{path, isDir, contentType}], available: {id: bool} }
    // runCommand(entry): called when one of the owner's commands is chosen
    // Returns the layout used (for tests).
    function arrange(menu, menuName, context, runCommand) {
        if (!engine)
            return [];
        let st = menu.crowState;
        if (!st)
            st = { parked: [], extras: [], subs: [] };

        // 1. Everything back into one pool, in the menu's current order.
        let pool = [];
        // Our submenus first, innermost first: their items back to the
        // pool, then each is removed from its parent (Qt disposes of the
        // item it made to hold it).
        for (let i = st.subs.length - 1; i >= 0; --i) {
            const sub = st.subs[i];
            if (!sub.menu)
                continue;
            while (sub.menu.count > 0)
                pool.push(sub.menu.takeItem(0));
            if (sub.parent)
                sub.parent.removeMenu(sub.menu);
        }
        while (menu.count > 0)
            pool.push(menu.takeItem(0));
        pool = pool.concat(st.parked);
        const extras = st.extras;
        pool = pool.filter(item => item && !extras.includes(item));
        // Newest first: a submenu's holder item goes before the submenu,
        // which may take it along anyway.
        for (let i = extras.length - 1; i >= 0; --i) {
            const x = extras[i];
            if (x && typeof x.destroy === "function")
                x.destroy();
        }
        st = { parked: [], extras: [], subs: [] };

        const builtins = {};
        const actions = [];
        const unknown = [];
        for (const item of pool) {
            const id = crowId(item);
            if (id === "|")
                st.parked.push(item); // omanta's own separators: ours replace them
            else if (id !== "")
                builtins[id] = item;
            else if (actionId(item) !== "")
                actions.push(item);
            else
                unknown.push(item); // something omanta added that we don't know: keep it
        }

        const entries = engine.layout(menuName, context);
        const available = context.available || ({});
        const used = new Set();
        const labels = {};

        const fill = (target, list) => {
            for (const e of list) {
                if (e.type === "builtin") {
                    const item = builtins[e.id];
                    if (!item || available[e.id] === false || used.has(item))
                        continue;
                    if (e.label !== undefined)
                        labels[e.id] = e.label;
                    if (item.icon)
                        item.icon.name = e.icon !== undefined ? e.icon : "";
                    target.addItem(item);
                    used.add(item);
                } else if (e.type === "separator") {
                    const s = separatorComponent.createObject(null);
                    st.extras.push(s);
                    target.addItem(s);
                } else if (e.type === "actions") {
                    for (const item of actions) {
                        if (!used.has(item)) {
                            target.addItem(item);
                            used.add(item);
                        }
                    }
                } else if (e.type === "action") {
                    const item = actions.find(a => actionId(a) === e.id && !used.has(a));
                    if (item) {
                        target.addItem(item);
                        used.add(item);
                    }
                } else if (e.type === "command") {
                    const mi = itemComponent.createObject(null, { text: e.label });
                    mi.objectName = "crowCommand:" + e.key;
                    if (e.icon !== undefined)
                        mi.icon.name = e.icon;
                    const entry = e;
                    mi.triggered.connect(() => runCommand(entry));
                    st.extras.push(mi);
                    target.addItem(mi);
                } else if (e.type === "submenu") {
                    const sm = menuComponent.createObject(null, { title: e.label });
                    sm.objectName = "crowSubmenu:" + e.label;
                    sm.font = menu.font;
                    st.extras.push(sm);
                    const record = { menu: sm, parent: null };
                    st.subs.push(record);
                    fill(sm, e.children);
                    if (sm.count > 0) {
                        target.addMenu(sm);
                        record.parent = target;
                    }
                }
            }
        };
        fill(menu, entries);

        for (const item of unknown)
            menu.addItem(item);
        for (const id in builtins) {
            if (!used.has(builtins[id]))
                st.parked.push(builtins[id]);
        }
        for (const item of actions) {
            if (!used.has(item))
                st.parked.push(item);
        }

        // 2. Separators around items that turn out not to show (an item
        // omanta hides by itself, like Extract Here on a non-archive).
        tidy(menu, st);

        menu.crowLabels = labels;
        menu.crowState = st;
        return entries;
    }

    function shows(item) {
        return item && item.visible !== false && !(item.height === 0 && item.implicitHeight > 0);
    }

    function isSeparator(item, st) {
        return st.extras.includes(item) && item.text === undefined;
    }

    function tidy(menu, st) {
        let seenItem = false;
        let pendingSep = null;
        for (let i = 0; i < menu.count; ++i) {
            const item = menu.itemAt(i);
            if (isSeparator(item, st)) {
                if (!seenItem || pendingSep) {
                    item.visible = false;
                    item.height = 0;
                } else {
                    pendingSep = item;
                }
            } else if (shows(item)) {
                seenItem = true;
                pendingSep = null;
            }
        }
        if (pendingSep) {
            pendingSep.visible = false;
            pendingSep.height = 0;
        }
    }

    // What a menu is opened on, from the tab.
    function contextFor(tab, available) {
        return {
            folder: tab ? tab.path : "",
            items: tab ? tab.crowSelection() : [],
            available: available || ({})
        };
    }
}
