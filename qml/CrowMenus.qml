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
    // menuName: "file" / "folder" / "empty" / "sidebar" / "tab"
    // context: { folder, items: [{path, isDir, contentType}], available: {id: bool} }
    // runCommand(entry): called when one of the owner's commands is chosen
    // Returns the layout used (for tests).
    //
    // Items that stay in the menu are reordered in place (moveItem), never
    // taken out and put back: an item taken out and re-added in the same
    // frame keeps drawing, but on the GPU renderer anything that changes
    // afterwards (the hover highlight, its text) draws blank.
    function arrange(menu, menuName, context, runCommand) {
        if (!engine)
            return [];
        const old = menu.crowState || { parked: [], extras: [], subs: [] };

        // 1. Everything we know of, in the menu's current order — nothing
        // moved yet. Items in our old submenus are taken out (their
        // submenus are about to go).
        let pool = [];
        for (let i = 0; i < menu.count; ++i)
            pool.push(menu.itemAt(i));
        for (let i = old.subs.length - 1; i >= 0; --i) {
            const sub = old.subs[i];
            if (!sub.menu)
                continue;
            while (sub.menu.count > 0)
                pool.push(sub.menu.takeItem(0));
        }
        pool = pool.concat(old.parked);
        // (A holder item Qt made for one of our old submenus isn't ours to
        // keep: it goes with its submenu below.)
        pool = pool.filter(item => item && !old.extras.includes(item)
                                   && !(item.subMenu && old.extras.includes(item.subMenu)));

        const st = { parked: [], extras: [], subs: [] };
        const builtins = {};
        const actions = [];
        const unknown = [];
        const omantaSeparators = [];
        for (const item of pool) {
            const id = crowId(item);
            if (id === "|")
                omantaSeparators.push(item); // ours replace them
            else if (id !== "")
                builtins[id] = item;
            else if (actionId(item) !== "")
                actions.push(item);
            else if (!unknown.includes(item))
                unknown.push(item); // something omanta added that we don't know: keep it
        }

        const entries = engine.layout(menuName, context);
        const available = context.available || ({});
        const used = new Set();
        const labels = {};

        // 2. What each menu should hold, in order (nothing moved yet).
        const plan = []; // [{ target, list }]
        const fill = (list) => {
            const out = [];
            for (const e of list) {
                if (e.type === "builtin") {
                    const item = builtins[e.id];
                    if (!item || available[e.id] === false || used.has(item))
                        continue;
                    if (e.label !== undefined)
                        labels[e.id] = e.label;
                    if (item.icon)
                        item.icon.name = e.icon !== undefined ? e.icon : "";
                    out.push(item);
                    used.add(item);
                } else if (e.type === "separator") {
                    const s = separatorComponent.createObject(null);
                    st.extras.push(s);
                    out.push(s);
                } else if (e.type === "actions") {
                    for (const item of actions) {
                        if (!used.has(item)) {
                            out.push(item);
                            used.add(item);
                        }
                    }
                } else if (e.type === "action") {
                    const item = actions.find(a => actionId(a) === e.id && !used.has(a));
                    if (item) {
                        out.push(item);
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
                    out.push(mi);
                } else if (e.type === "submenu") {
                    const children = fill(e.children);
                    if (children.length === 0)
                        continue;
                    const sm = menuComponent.createObject(null, { title: e.label });
                    sm.objectName = "crowSubmenu:" + e.label;
                    sm.font = menu.font;
                    st.extras.push(sm);
                    st.subs.push({ menu: sm, parent: null });
                    plan.push({ target: sm, list: children });
                    out.push({ submenu: sm });
                }
            }
            return out;
        };
        const top = fill(entries).concat(unknown);
        const wanted = new Set(top);

        // 3. Out of the menu: our old submenus (innermost first; Qt
        // disposes of the item it made to hold each), then whatever else
        // isn't wanted at the top level.
        for (let i = old.subs.length - 1; i >= 0; --i) {
            const sub = old.subs[i];
            if (sub.menu && sub.parent)
                sub.parent.removeMenu(sub.menu);
        }
        const discard = [];
        for (let i = menu.count - 1; i >= 0; --i) {
            const item = menu.itemAt(i);
            if (wanted.has(item))
                continue;
            menu.takeItem(i);
            if (old.extras.includes(item))
                discard.push(item);
        }

        // 4. The new submenus' contents, then the top level in place.
        for (const p of plan) {
            for (const item of p.list) {
                if (item.submenu) {
                    p.target.addMenu(item.submenu);
                    st.subs.find(r => r.menu === item.submenu).parent = p.target;
                } else {
                    p.target.addItem(item);
                }
            }
        }
        for (let k = 0; k < top.length; ++k) {
            const item = top[k];
            if (item.submenu) {
                menu.insertMenu(k, item.submenu);
                st.subs.find(r => r.menu === item.submenu).parent = menu;
                continue;
            }
            let j = -1;
            for (let i = k; i < menu.count; ++i) {
                if (menu.itemAt(i) === item) {
                    j = i;
                    break;
                }
            }
            if (j === k)
                continue;
            if (j > k)
                menu.moveItem(j, k);
            else
                menu.insertItem(k, item);
        }

        // 5. Old extras go; unused built-ins and actions are set aside.
        for (let i = discard.length - 1; i >= 0; --i) {
            const x = discard[i];
            if (x && typeof x.destroy === "function")
                x.destroy();
        }
        for (let i = old.extras.length - 1; i >= 0; --i) {
            const x = old.extras[i];
            if (x && !discard.includes(x) && typeof x.destroy === "function")
                x.destroy();
        }
        st.parked = omantaSeparators.slice();
        for (const id in builtins) {
            if (!used.has(builtins[id]))
                st.parked.push(builtins[id]);
        }
        for (const item of actions) {
            if (!used.has(item))
                st.parked.push(item);
        }

        // 6. Separators around items that turn out not to show (an item
        // omanta hides by itself, like Extract Here on a non-archive).
        tidy(menu, st);

        menu.crowLabels = labels;
        menu.crowState = st;
        // 7. Wide enough for every label (Qt's menus are a fixed width and cut
        // longer text off with "…"). Again once the labels have settled.
        fitWidth(menu);
        Qt.callLater(fitWidth, menu);
        return entries;
    }

    function fitWidth(menu) {
        if (!menu)
            return;
        let widest = 0;
        for (let i = 0; i < menu.count; ++i) {
            const item = menu.itemAt(i);
            if (!item)
                continue;
            if (item.subMenu)
                fitWidth(item.subMenu);
            if (shows(item))
                widest = Math.max(widest, item.implicitWidth);
        }
        const least = menu.implicitBackgroundWidth + menu.leftInset + menu.rightInset;
        menu.width = Math.ceil(Math.max(least, widest + menu.leftPadding + menu.rightPadding));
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
