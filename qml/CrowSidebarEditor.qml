import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Omanta.Runtime

// crow-files: the sidebar editor (phase 5 step 3; spec: "Sidebar").
//
// Edits ~/.config/crow-files/sidebar.toml through crow::SidebarLayout. The
// draft is the file as plain maps; after every change the list is laid out
// again by the same code the sidebar uses (SidebarLayout.arrange), so what
// the list shows is what the sidebar will show. Any row can be dragged
// anywhere: an entry goes into the section above where it's dropped (pinned
// there, with the ones above it, in the order shown), a section heading takes
// its whole section along. Nothing is written until Save.
Dialog {
    id: root
    objectName: "sidebarEditor"

    anchors.centerIn: Overlay.overlay
    margins: Sizes.px(8)
    clip: true
    width: Sizes.fit(760, Overlay.overlay ? Overlay.overlay.width : 0)
    height: Math.min(Sizes.px(720), Overlay.overlay ? Overlay.overlay.height - Sizes.px(40) : Sizes.px(720))
    modal: true
    closePolicy: Popup.NoAutoClose
    title: qsTr("Edit Sidebar")
    padding: Sizes.px(16)
    topPadding: Sizes.px(8)

    readonly property QtObject engine: Platform.crowSidebar
    property var model: null        // the window's sidebar list (a SidebarModel)
    property string currentFolder: ""
    property var draft: ({})
    property var rows: []
    property bool dirty: false
    property int selectedRow: -1
    property string message: ""
    // While a row is dragged: which one, and the gap it would go into (a
    // gap g is just above row g; rows.length is the very end).
    property int dragFrom: -1
    property int dropGap: -1
    readonly property int rowHeight: Sizes.px(34)

    readonly property var typeValues: ["any", "pictures", "videos", "music", "documents", "pdf", "text",
                                       "spreadsheets", "presentations", "illustration", "folders"]
    readonly property var typeLabels: [qsTr("Any type"), qsTr("Pictures"), qsTr("Videos"), qsTr("Music"),
                                       qsTr("Documents"), qsTr("PDF"), qsTr("Text"), qsTr("Spreadsheets"),
                                       qsTr("Presentations"), qsTr("Illustrations"), qsTr("Folders")]
    readonly property var changedValues: ["any", "today", "yesterday", "week", "month", "year"]
    readonly property var changedLabels: [qsTr("Any time"), qsTr("Today"), qsTr("Since yesterday"),
                                          qsTr("This week"), qsTr("This month"), qsTr("This year")]

    // Like DialogCloseButton, but asks before throwing changes away.
    readonly property Item closeButton: ToolbarButton {
        parent: root.contentItem ? root.contentItem.parent : null
        anchors.top: parent ? parent.top : undefined
        anchors.right: parent ? parent.right : undefined
        anchors.margins: Sizes.px(6)
        z: 10
        symbol: "✕"
        symbolSize: Sizes.px(13)
        tip: qsTr("Close")
        onTriggered: root.requestClose()
    }

    background: Rectangle {
        color: Qt.alpha(Colors.chrome, 1)
        border.color: Colors.border
        border.width: Sizes.line
        radius: Colors.radius
    }

    header: Label {
        text: root.title
        textFormat: Text.PlainText
        color: Colors.text
        font.pixelSize: Sizes.text(16)
        font.bold: true
        leftPadding: root.leftPadding
        topPadding: Sizes.px(16)
    }

    // ---- opening and closing -----------------------------------------------

    function show(sidebarModel, folder) {
        model = sidebarModel;
        currentFolder = folder || "";
        draft = engine.draft();
        dirty = false;
        message = "";
        selectedRow = -1;
        refresh();
        open();
    }

    function requestClose() {
        if (dirty)
            discardConfirm.open();
        else
            close();
    }

    Shortcut {
        sequence: "Escape"
        enabled: root.opened && !entryEditor.opened && !sectionEditor.opened && !discardConfirm.opened
        onActivated: root.requestClose()
    }

    onClosed: { rows = []; draft = {}; dirty = false; }

    function save() {
        const problem = engine.save(draft);
        if (problem !== "") {
            message = problem;
            return;
        }
        dirty = false;
        close();
    }

    // ---- the draft ---------------------------------------------------------

    function refresh() {
        rows = engine.arrange(draft, model);
    }

    // A copy to change; QML only notices a var property when it's replaced.
    function copy() {
        const d = JSON.parse(JSON.stringify(draft || {}));
        d.sections = d.sections || [];
        d.entries = d.entries || [];
        return d;
    }

    function touch(d) {
        draft = d;
        dirty = true;
        message = "";
        refresh();
    }

    // The entry in `d` for a row, made if the row has none yet.
    function entryFor(d, row) {
        if (row.entry >= 0)
            return row.entry;
        d.entries.push({ match: row.match, name: "", icon: "", section: "", hidden: false, pinned: false });
        return d.entries.length - 1;
    }

    // Every section in `d`, in the order shown, so they can be moved.
    function allSections(d) {
        const list = [];
        for (const r of rows) {
            if (r.kind !== "section")
                continue;
            const have = d.sections.find(s => s.id === r.id);
            list.push(have || { id: r.id, name: "", hidden: false });
        }
        d.sections = list;
    }

    function sectionEntries(id) {
        return rows.filter(r => r.kind === "entry" && r.section === id);
    }

    function sectionChoices() {
        return rows.filter(r => r.kind === "section");
    }

    // ---- what rows can do ----------------------------------------------------

    function toggleHidden(row) {
        const d = copy();
        if (row.kind === "section") {
            allSections(d);
            const s = d.sections.find(x => x.id === row.id);
            s.hidden = !row.hidden;
        } else {
            const i = entryFor(d, row);
            d.entries[i].hidden = !row.hidden;
        }
        touch(d);
    }

    // Is `a` the same row as `b` (a copy of it counts)?
    function sameRow(a, b) {
        if (!a || !b || a.kind !== b.kind)
            return false;
        if (a.kind === "section")
            return a.id === b.id;
        return a.entry === b.entry && a.match === b.match && a.name === b.name && a.location === b.location
               && a.type === b.type && a.section === b.section;
    }
    function rowIndex(row) {
        return rows.findIndex(r => sameRow(r, row));
    }

    // The gap (0 … rows.length) nearest to y in the list's content.
    function gapAt(y) {
        return Math.max(0, Math.min(rows.length, Math.round(y / rowHeight)));
    }

    // Puts `row` (an entry) at `pos` among the entries of section `sectionId`:
    // it and everything above it there get pinned in that order (and the
    // ones already pinned below, or old pins would jump ahead).
    function placeEntry(row, sectionId, pos) {
        row = rows[rowIndex(row)];
        if (!row)
            return;
        const order = sectionEntries(sectionId).filter(r => r !== row);
        pos = Math.max(0, Math.min(order.length, pos));
        order.splice(pos, 0, row);
        const d = copy();
        const moved = entryFor(d, row);
        const e = d.entries[moved];
        // Back in a place's own section, no need to say so in the file.
        e.section = row.type === "place" && sectionId === row.defaultSection ? "" : sectionId;
        let last = pos;
        for (let k = 0; k < order.length; ++k)
            if (order[k].pinned)
                last = Math.max(last, k);
        const pinned = [];
        for (let k = 0; k <= last; ++k) {
            const i = order[k] === row ? moved : entryFor(d, order[k]);
            d.entries[i].pinned = true;
            pinned.push(d.entries[i]);
        }
        // Pinned entries keep the file's order: put these last, as shown.
        d.entries = d.entries.filter(x => pinned.indexOf(x) < 0).concat(pinned);
        touch(d);
        const now = d.entries.indexOf(e);
        selectedRow = rows.findIndex(r => r.kind === "entry" && r.entry === now);
    }

    // Row `from` dropped into gap `gap`.
    function dropAt(from, gap) {
        const row = rows[from];
        if (!row || gap < 0 || gap === from || gap === from + 1)
            return;
        if (row.kind === "section") {
            // Its whole section goes after the sections that start above the gap.
            let before = 0;
            for (let k = 0; k < gap; ++k)
                if (rows[k].kind === "section" && k !== from)
                    ++before;
            const d = copy();
            allSections(d);
            const at = d.sections.findIndex(x => x.id === row.id);
            const moved = d.sections.splice(at, 1)[0];
            d.sections.splice(before, 0, moved);
            touch(d);
            selectedRow = rows.findIndex(r => r.kind === "section" && r.id === row.id);
            return;
        }
        // An entry: into the section whose heading is the nearest above the gap.
        let head = -1;
        for (let k = Math.min(gap, rows.length) - 1; k >= 0; --k)
            if (rows[k].kind === "section") {
                head = k;
                break;
            }
        if (head < 0)
            head = rows.findIndex(r => r.kind === "section");
        if (head < 0)
            return;
        let pos = 0;
        for (let k = head + 1; k < gap && k < rows.length; ++k)
            if (rows[k].kind === "entry" && k !== from)
                ++pos;
        placeEntry(row, rows[head].id, pos);
    }

    // One step up or down; past the end of its section it goes into the next.
    function moveEntry(row, delta) {
        const at = rowIndex(row);
        if (at < 0)
            return;
        if (delta < 0 && at > 1)
            dropAt(at, at - 1);
        else if (delta > 0 && at + 1 < rows.length)
            dropAt(at, at + 2);
    }

    // A new separator line under the chosen row (or at the top).
    function addSeparator() {
        const chosen = rows[selectedRow];
        let sectionId = "", pos = 0;
        if (chosen && chosen.kind === "entry") {
            sectionId = chosen.section;
            pos = sectionEntries(sectionId).findIndex(r => sameRow(r, chosen)) + 1;
        } else {
            const head = chosen || rows.find(r => r.kind === "section");
            if (!head)
                return;
            sectionId = head.id;
        }
        const d = copy();
        d.entries.push({ separator: true, name: "", icon: "", section: sectionId, hidden: false, pinned: false });
        touch(d);
        const added = rows.find(r => r.kind === "entry" && r.entry === d.entries.length - 1);
        if (added)
            placeEntry(added, sectionId, pos);
    }

    function moveSection(row, delta) {
        const d = copy();
        allSections(d);
        const at = d.sections.findIndex(s => s.id === row.id);
        const to = at + delta;
        if (at < 0 || to < 0 || to >= d.sections.length)
            return;
        d.sections.splice(to, 0, d.sections.splice(at, 1)[0]);
        touch(d);
        selectedRow = rows.findIndex(r => r.kind === "section" && r.id === row.id);
    }

    // A place back as omanta has it; the owner's own entries go.
    function resetEntry(row) {
        if (row.entry < 0)
            return;
        const d = copy();
        d.entries.splice(row.entry, 1);
        touch(d);
    }

    function removeSection(row) {
        const d = copy();
        d.sections = d.sections.filter(s => s.id !== row.id);
        for (const e of d.entries)
            if (e.section === row.id)
                e.section = "";
        touch(d);
    }

    function resetSection(row) {
        const d = copy();
        const s = d.sections.find(x => x.id === row.id);
        if (s) {
            s.name = "";
            s.hidden = false;
        }
        touch(d);
    }

    function setHeaders(on) {
        const d = copy();
        d.headers = on;
        touch(d);
    }

    function resetAll() {
        touch({ headers: false, sections: [], entries: [] });
    }

    function rowNote(row) {
        if (row.kind === "section")
            return row.hidden ? qsTr("hidden") : row.header ? qsTr("has a heading") : "";
        const bits = [];
        if (row.missing)
            bits.push(qsTr("not connected now"));
        if (row.type === "search") {
            const s = row.search || {};
            const what = [];
            if (s.text)
                what.push(qsTr("“%1”").arg(s.text));
            if (s.type && s.type !== "any")
                what.push(typeLabels[Math.max(0, typeValues.indexOf(s.type))].toLowerCase());
            if (s.changed && s.changed !== "any")
                what.push(changedLabels[Math.max(0, changedValues.indexOf(s.changed))].toLowerCase());
            bits.push(qsTr("search in %1: %2").arg(s.folder).arg(what.join(", ")));
        } else if (row.type === "folder") {
            bits.push(row.location);
        }
        if (row.type === "place" && row.name !== row.defaultName && row.defaultName !== "")
            bits.push(qsTr("was “%1”").arg(row.defaultName));
        if (row.pinned)
            bits.push(qsTr("pinned"));
        return bits.join(" · ");
    }

    // ---- layout ----------------------------------------------------------------

    contentItem: ColumnLayout {
        spacing: Sizes.px(10)

        Text {
            Layout.fillWidth: true
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: Colors.textDim
            font.pixelSize: Sizes.text(12)
            text: qsTr("Drag any row to where you want it: an entry goes under the heading above where you drop it, and a heading takes its whole section along. ▲ ▼ move one step. Tick what shows. Edit renames or changes the icon; Reset puts it back.")
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            color: Colors.window
            border.color: Colors.border
            border.width: Sizes.line
            radius: Colors.radius
            clip: true

            ListView {
                id: rowList
                objectName: "sidebarEditorRows"
                anchors.fill: parent
                anchors.margins: Sizes.px(4)
                model: root.rows.length
                boundsBehavior: Flickable.StopAtBounds
                interactive: root.dragFrom < 0
                ScrollBar.vertical: ScrollBar {}

                // Where the dragged row would go.
                Rectangle {
                    objectName: "sidebarEditorDropLine"
                    visible: root.dragFrom >= 0 && root.dropGap >= 0
                    z: 5
                    x: Sizes.px(4)
                    y: root.dropGap * root.rowHeight - height / 2
                    width: rowList.width - Sizes.px(18)
                    height: Sizes.px(3)
                    radius: height / 2
                    color: Colors.accent
                }

                delegate: Rectangle {
                    id: rowItem
                    required property int index
                    readonly property var row: root.rows[index] || ({})
                    readonly property bool isSection: row.kind === "section"
                    readonly property bool isSeparator: row.type === "separator"
                    objectName: "sidebarEditorRow"
                    // For tests: what this row is.
                    readonly property string rowName: isSection ? (row.title || "") : (row.name || "")
                    width: rowList.width - Sizes.px(10)
                    height: root.rowHeight
                    radius: Sizes.px(4)
                    color: index === root.selectedRow ? Colors.selection
                         : rowHover.hovered ? Colors.hover : "transparent"
                    opacity: root.dragFrom === index ? 0.5 : 1

                    HoverHandler { id: rowHover }
                    // Click selects, double-click edits, press and move drags
                    // the row (the buttons on it keep their own clicks).
                    MouseArea {
                        id: rowDrag
                        objectName: "rowDrag"
                        anchors.fill: parent
                        preventStealing: true
                        cursorShape: root.dragFrom >= 0 ? Qt.ClosedHandCursor : Qt.OpenHandCursor
                        property real startY: 0
                        function place(mouse) {
                            const inList = mapToItem(rowList, mouse.x, mouse.y);
                            // Near an edge, the list scrolls along.
                            if (inList.y < Sizes.px(24))
                                rowList.contentY = Math.max(0, rowList.contentY - Sizes.px(12));
                            else if (inList.y > rowList.height - Sizes.px(24))
                                rowList.contentY = Math.min(Math.max(0, rowList.contentHeight - rowList.height),
                                                            rowList.contentY + Sizes.px(12));
                            root.dropGap = root.gapAt(mapToItem(rowList.contentItem, mouse.x, mouse.y).y);
                        }
                        onPressed: mouse => {
                            startY = mouse.y;
                            root.selectedRow = rowItem.index;
                        }
                        onPositionChanged: mouse => {
                            if (root.dragFrom < 0 && Math.abs(mouse.y - startY) < Sizes.px(6))
                                return;
                            root.dragFrom = rowItem.index;
                            place(mouse);
                        }
                        onReleased: {
                            const from = root.dragFrom, gap = root.dropGap;
                            root.dragFrom = -1;
                            root.dropGap = -1;
                            if (from >= 0)
                                root.dropAt(from, gap);
                        }
                        onCanceled: {
                            root.dragFrom = -1;
                            root.dropGap = -1;
                        }
                        onDoubleClicked: {
                            if (rowItem.isSection)
                                sectionEditor.edit(rowItem.row);
                            else if (!rowItem.isSeparator)
                                entryEditor.edit(rowItem.row);
                        }
                    }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: Sizes.px(4)
                        anchors.rightMargin: Sizes.px(4)
                        spacing: Sizes.px(6)

                        // The handle: the whole row drags, this says so.
                        Text {
                            textFormat: Text.PlainText
                            text: "⠿"
                            color: Colors.textDim
                            font.pixelSize: Sizes.text(14)
                            Layout.leftMargin: rowItem.isSection ? 0 : Sizes.px(18)
                        }

                        CheckBox {
                            objectName: "shownBox"
                            checked: !rowItem.row.hidden
                            onToggled: root.toggleHidden(rowItem.row)
                            ToolTip.visible: hovered
                            ToolTip.text: rowItem.isSection ? qsTr("Show this section") : qsTr("Show in the sidebar")
                            ToolTip.delay: 600
                        }

                        Image {
                            visible: !rowItem.isSection && !rowItem.isSeparator
                            source: rowItem.isSection || !rowItem.row.iconSource ? ""
                                    : Colors.tint(rowItem.row.iconSource, Colors.textDim)
                            sourceSize: Qt.size(Sizes.px(16), Sizes.px(16))
                        }

                        // A separator shows as the line it is.
                        Rectangle {
                            visible: rowItem.isSeparator
                            Layout.preferredWidth: Sizes.px(120)
                            Layout.preferredHeight: Sizes.px(1)
                            color: rowItem.row.hidden ? Colors.border : Colors.textDim
                        }

                        Text {
                            textFormat: Text.PlainText
                            visible: !rowItem.isSeparator
                            text: rowItem.rowName
                            color: rowItem.row.hidden ? Colors.textDim : Colors.text
                            font.pixelSize: rowItem.isSection ? Sizes.text(13) : Sizes.text(13)
                            font.bold: rowItem.isSection
                            font.strikeout: rowItem.row.hidden === true
                            elide: Text.ElideRight
                            Layout.maximumWidth: rowItem.width * 0.4
                        }

                        Text {
                            textFormat: Text.PlainText
                            text: root.rowNote(rowItem.row)
                            color: Colors.textDim
                            font.pixelSize: Sizes.text(11)
                            elide: Text.ElideMiddle
                            Layout.fillWidth: true
                        }

                        ToolButton {
                            objectName: "upButton"
                            text: "▲"
                            font.pixelSize: Sizes.text(10)
                            onClicked: rowItem.isSection ? root.moveSection(rowItem.row, -1) : root.moveEntry(rowItem.row, -1)
                            ToolTip.visible: hovered
                            ToolTip.text: qsTr("Move up")
                            ToolTip.delay: 600
                        }
                        ToolButton {
                            objectName: "downButton"
                            text: "▼"
                            font.pixelSize: Sizes.text(10)
                            onClicked: rowItem.isSection ? root.moveSection(rowItem.row, 1) : root.moveEntry(rowItem.row, 1)
                            ToolTip.visible: hovered
                            ToolTip.text: qsTr("Move down")
                            ToolTip.delay: 600
                        }
                        ToolButton {
                            objectName: "editButton"
                            visible: !rowItem.isSeparator
                            text: rowItem.isSection ? qsTr("Rename") : qsTr("Edit")
                            font.pixelSize: Sizes.text(11)
                            onClicked: rowItem.isSection ? sectionEditor.edit(rowItem.row) : entryEditor.edit(rowItem.row)
                        }
                        ToolButton {
                            objectName: "resetButton"
                            readonly property bool own: !rowItem.isSection && rowItem.row.type !== "place"
                            visible: rowItem.isSection ? (rowItem.row.builtin ? (rowItem.row.name !== "" || rowItem.row.hidden) : true)
                                                       : rowItem.row.entry >= 0
                            text: own || (rowItem.isSection && !rowItem.row.builtin) ? qsTr("Remove") : qsTr("Reset")
                            font.pixelSize: Sizes.text(11)
                            onClicked: rowItem.isSection ? (rowItem.row.builtin ? root.resetSection(rowItem.row)
                                                                                : root.removeSection(rowItem.row))
                                                         : root.resetEntry(rowItem.row)
                            ToolTip.visible: hovered
                            ToolTip.text: own ? qsTr("Take it out of the sidebar")
                                        : rowItem.isSection && !rowItem.row.builtin
                                          ? qsTr("Remove the section; its entries go back where they were")
                                          : qsTr("Back to how omanta has it")
                            ToolTip.delay: 600
                        }
                    }
                }
            }
        }

        Flow {
            Layout.fillWidth: true
            spacing: Sizes.px(8)
            Button {
                objectName: "addSection"
                text: qsTr("Add Section…")
                onClicked: sectionEditor.create()
            }
            Button {
                objectName: "addFolder"
                text: qsTr("Add Folder…")
                onClicked: entryEditor.create("folder")
            }
            Button {
                objectName: "addSearch"
                text: qsTr("Add Saved Search…")
                onClicked: entryEditor.create("search")
            }
            Button {
                objectName: "addSeparator"
                text: qsTr("Add Separator Line")
                onClicked: root.addSeparator()
                ToolTip.visible: hovered
                ToolTip.text: qsTr("A line under the chosen row; drag it where you want it")
                ToolTip.delay: 600
            }
            CheckBox {
                objectName: "headersBox"
                text: qsTr("Heading on every section")
                checked: root.draft.headers === true
                onToggled: root.setHeaders(checked)
            }
            Button {
                objectName: "resetAll"
                text: qsTr("Reset Everything")
                onClicked: root.resetAll()
                ToolTip.visible: hovered
                ToolTip.text: qsTr("The sidebar as omanta has it (Save to keep it)")
                ToolTip.delay: 600
            }
        }

        Text {
            Layout.fillWidth: true
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            font.pixelSize: Sizes.text(11)
            color: root.message !== "" || (root.engine && root.engine.problem !== "") ? Colors.error : Colors.textDim
            text: root.message !== "" ? root.message
                : root.engine && root.engine.problem !== ""
                  ? qsTr("%1. Saving here replaces the file; the old one is kept as sidebar.toml.bak.").arg(root.engine.problem)
                  : qsTr("Saving writes ~/.config/crow-files/sidebar.toml and keeps the previous file as sidebar.toml.bak.")
        }
    }

    footer: DialogButtonBox {
        Button {
            text: qsTr("Cancel")
            onClicked: root.requestClose()
        }
        Button {
            objectName: "sidebarEditorSave"
            text: qsTr("Save")
            enabled: root.dirty
            highlighted: true
            onClicked: root.save()
        }
    }

    ConfirmDialog {
        id: discardConfirm
        objectName: "sidebarEditorDiscard"
        message: qsTr("Discard your changes to the sidebar?")
        confirmText: qsTr("Discard")
        onConfirmed: root.close()
    }

    // ---- a section's name ----------------------------------------------------

    Dialog {
        id: sectionEditor
        objectName: "sidebarSectionEditor"

        anchors.centerIn: Overlay.overlay
        margins: Sizes.px(8)
        width: Sizes.fit(440, Overlay.overlay ? Overlay.overlay.width : 0)
        modal: true
        closePolicy: Popup.CloseOnEscape
        title: sectionId === "" ? qsTr("New Section") : qsTr("Rename Section")

        property string sectionId: ""  // "" = a new section
        property bool builtin: false
        property string problem: ""

        function create() {
            sectionId = "";
            builtin = false;
            problem = "";
            sectionName.text = "";
            open();
            sectionName.forceActiveFocus();
        }

        function edit(row) {
            sectionId = row.id;
            builtin = row.builtin;
            problem = "";
            sectionName.text = row.name || "";
            open();
            sectionName.forceActiveFocus();
        }

        function accept2() {
            const name = sectionName.text.trim();
            const d = root.copy();
            root.allSections(d);
            if (sectionId === "") {
                if (name === "") {
                    problem = qsTr("A new section needs a name.");
                    return;
                }
                let base = name.toLowerCase().replace(/[^a-z0-9]+/g, "-").replace(/^-+|-+$/g, "") || "section";
                if (!/^[a-z0-9]/.test(base))
                    base = "s" + base;
                let newId = base;
                for (let n = 2; d.sections.some(s => s.id === newId); ++n)
                    newId = base + "-" + n;
                d.sections.unshift({ id: newId, name: name, hidden: false });
            } else {
                const s = d.sections.find(x => x.id === sectionId);
                s.name = name;
            }
            root.touch(d);
            close();
        }

        background: Rectangle {
            color: Qt.alpha(Colors.chrome, 1)
            border.color: Colors.border
            border.width: Sizes.line
            radius: Colors.radius
        }
        header: Label {
            text: sectionEditor.title
            textFormat: Text.PlainText
            color: Colors.text
            font.pixelSize: Sizes.text(15)
            font.bold: true
            leftPadding: Sizes.px(16)
            topPadding: Sizes.px(14)
        }
        contentItem: ColumnLayout {
            spacing: Sizes.px(6)
            TextField {
                id: sectionName
                objectName: "sectionName"
                Layout.fillWidth: true
                placeholderText: sectionEditor.builtin ? qsTr("No heading") : qsTr("Name")
                onAccepted: sectionEditor.accept2()
            }
            Text {
                Layout.fillWidth: true
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                color: sectionEditor.problem !== "" ? Colors.error : Colors.textDim
                font.pixelSize: Sizes.text(11)
                text: sectionEditor.problem !== "" ? sectionEditor.problem
                    : qsTr("A named section gets a heading you can click to fold it away.")
            }
        }
        footer: DialogButtonBox {
            Button {
                text: qsTr("Cancel")
                onClicked: sectionEditor.close()
            }
            Button {
                objectName: "sectionOk"
                text: sectionEditor.sectionId === "" ? qsTr("Add") : qsTr("Done")
                highlighted: true
                onClicked: sectionEditor.accept2()
            }
        }
    }

    // ---- one entry -------------------------------------------------------------

    Dialog {
        id: entryEditor
        objectName: "sidebarEntryEditor"

        anchors.centerIn: Overlay.overlay
        margins: Sizes.px(8)
        width: Sizes.fit(520, Overlay.overlay ? Overlay.overlay.width : 0)
        modal: true
        closePolicy: Popup.CloseOnEscape

        property var row: null      // null: a new folder or saved search
        property string type: ""    // "place", "folder" or "search"
        property string problem: ""
        readonly property bool isSearch: type === "search"
        readonly property bool isFolder: type === "folder"

        title: row === null ? (isSearch ? qsTr("New Saved Search") : qsTr("New Folder"))
             : (row.name || row.defaultName || "")

        function create(kind) {
            row = null;
            type = kind;
            fill({ name: "", icon: "", section: "places",
                   search: { folder: root.currentFolder, text: "", type: "any", changed: "any", subfolders: true },
                   location: root.currentFolder });
            open();
        }

        function edit(r) {
            row = r;
            type = r.type;
            fill(r);
            open();
        }

        function fill(r) {
            problem = "";
            const entry = r.entry >= 0 && root.draft.entries ? root.draft.entries[r.entry] : null;
            nameField.text = entry ? (entry.name || "") : (r.name || "");
            nameField.placeholderText = r.defaultName || "";
            iconField.text = r.icon || "";
            const choices = root.sectionChoices();
            sectionCombo.model = choices.map(c => c.title);
            sectionCombo.ids = choices.map(c => c.id);
            sectionCombo.currentIndex = Math.max(0, sectionCombo.ids.indexOf(r.section || "places"));
            const s = r.search || {};
            folderField.text = isSearch ? (s.folder || "") : (r.location || "");
            textField.text = s.text || "";
            typeCombo.currentIndex = Math.max(0, root.typeValues.indexOf(s.type || "any"));
            changedCombo.currentIndex = Math.max(0, root.changedValues.indexOf(s.changed || "any"));
            subfoldersBox.checked = s.subfolders !== false;
        }

        function accept2() {
            const name = nameField.text.trim();
            const folder = folderField.text.trim();
            const section = sectionCombo.ids[sectionCombo.currentIndex] || "";
            if ((isSearch || isFolder) && !/^(\/|~|[a-z]+:\/)/.test(folder)) {
                problem = qsTr("Give the folder's full path, like ~/Pictures.");
                return;
            }
            if (isSearch && name === "") {
                problem = qsTr("A saved search needs a name.");
                return;
            }
            if (isSearch && textField.text.trim() === "" && typeCombo.currentIndex === 0 && changedCombo.currentIndex === 0) {
                problem = qsTr("Choose at least one: part of the name, a type, or when it changed.");
                return;
            }
            const d = root.copy();
            let i;
            if (row === null) {
                d.entries.push({});
                i = d.entries.length - 1;
            } else {
                i = root.entryFor(d, row);
            }
            const e = d.entries[i];
            e.name = name;
            e.icon = iconField.text.trim();
            // Back in its own section, no need to say so in the file.
            e.section = row !== null && row.type === "place" && section === row.defaultSection ? "" : section;
            e.hidden = e.hidden === true;
            e.pinned = e.pinned === true;
            if (isFolder) {
                e.path = folder;
            } else if (isSearch) {
                e.search = folder;
                e.text = textField.text.trim();
                e.type = root.typeValues[typeCombo.currentIndex];
                e.changed = root.changedValues[changedCombo.currentIndex];
                e.subfolders = subfoldersBox.checked;
            }
            root.touch(d);
            close();
        }

        background: Rectangle {
            color: Qt.alpha(Colors.chrome, 1)
            border.color: Colors.border
            border.width: Sizes.line
            radius: Colors.radius
        }
        header: Label {
            text: entryEditor.title
            textFormat: Text.PlainText
            color: Colors.text
            font.pixelSize: Sizes.text(15)
            font.bold: true
            leftPadding: Sizes.px(16)
            topPadding: Sizes.px(14)
        }

        contentItem: GridLayout {
            columns: 2
            columnSpacing: Sizes.px(10)
            rowSpacing: Sizes.px(6)

            Label { textFormat: Text.PlainText; text: qsTr("Name"); color: Colors.text }
            TextField { id: nameField; objectName: "entryName"; Layout.fillWidth: true }

            Label { textFormat: Text.PlainText; visible: entryEditor.isFolder || entryEditor.isSearch
                    text: entryEditor.isSearch ? qsTr("Look in") : qsTr("Folder"); color: Colors.text }
            TextField {
                id: folderField
                objectName: "entryFolder"
                visible: entryEditor.isFolder || entryEditor.isSearch
                Layout.fillWidth: true
                placeholderText: "~/Pictures"
            }

            Label { textFormat: Text.PlainText; visible: entryEditor.isSearch; text: qsTr("Name contains"); color: Colors.text }
            TextField {
                id: textField
                objectName: "entryText"
                visible: entryEditor.isSearch
                Layout.fillWidth: true
                placeholderText: qsTr("any name")
            }
            Label { textFormat: Text.PlainText; visible: entryEditor.isSearch; text: qsTr("Type"); color: Colors.text }
            ComboBox {
                id: typeCombo
                objectName: "entryType"
                visible: entryEditor.isSearch
                model: root.typeLabels
            }
            Label { textFormat: Text.PlainText; visible: entryEditor.isSearch; text: qsTr("Changed"); color: Colors.text }
            ComboBox {
                id: changedCombo
                objectName: "entryChanged"
                visible: entryEditor.isSearch
                model: root.changedLabels
            }
            Item { visible: entryEditor.isSearch; width: 1; height: 1 }
            CheckBox {
                id: subfoldersBox
                visible: entryEditor.isSearch
                text: qsTr("Look in the folders inside it too")
            }

            Label { textFormat: Text.PlainText; text: qsTr("Section"); color: Colors.text }
            ComboBox {
                id: sectionCombo
                objectName: "entrySection"
                property var ids: []
            }

            Label { textFormat: Text.PlainText; text: qsTr("Icon"); color: Colors.text }
            TextField {
                id: iconField
                Layout.fillWidth: true
                placeholderText: qsTr("leave empty for the usual one")
            }
            Item { width: 1; height: 1 }
            Text {
                Layout.fillWidth: true
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                color: Colors.textDim
                font.pixelSize: Sizes.text(11)
                text: qsTr("Icons that show: folder, user-home, folder-documents, folder-download, folder-music, folder-pictures, folder-videos, user-trash, starred, user-bookmarks, network-workgroup, drive-harddisk, image-x-generic, system-search.")
            }

            Text {
                Layout.columnSpan: 2
                Layout.fillWidth: true
                visible: entryEditor.problem !== ""
                text: entryEditor.problem
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                color: Colors.error
            }
        }

        footer: DialogButtonBox {
            Button {
                text: qsTr("Cancel")
                onClicked: entryEditor.close()
            }
            Button {
                objectName: "entryOk"
                text: entryEditor.row === null ? qsTr("Add") : qsTr("Done")
                highlighted: true
                onClicked: entryEditor.accept2()
            }
        }
    }
}
