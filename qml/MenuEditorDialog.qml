import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Omanta.Runtime

// crow-files: the menu editor (phase 4 step 3; spec: "Context menus").
//
// Edits ~/.config/crow-files/menus.toml through crow::MenuLayout. Each menu
// is a flat list of rows ({e: entry, depth}) while it's being edited: a row
// at depth n sits inside the nearest submenu above it at depth n - 1. Drag a
// row's handle to move it (a submenu takes its items along); dropping under
// a submenu's name puts it inside. The preview on the right is the real
// layout code run on the draft, for a sample selection. Nothing is written
// until Save, which saves every menu that was changed.
Dialog {
    id: root
    objectName: "menuEditor"

    anchors.centerIn: Overlay.overlay
    margins: Sizes.px(8)
    clip: true
    width: Sizes.fit(1000, Overlay.overlay ? Overlay.overlay.width : 0)
    height: Math.min(Sizes.px(720), Overlay.overlay ? Overlay.overlay.height - Sizes.px(40) : Sizes.px(720))
    modal: true
    closePolicy: Popup.NoAutoClose
    title: qsTr("Edit Menus")
    padding: Sizes.px(16)
    topPadding: Sizes.px(8)

    // What's selected in the window, for the "What's selected now" sample.
    property var currentContext: ({})
    readonly property QtObject engine: Platform.crowMenus

    readonly property var menuNames: ["file", "folder", "empty", "sidebar", "tab"]
    readonly property var menuTitles: [qsTr("Files"), qsTr("Folders"), qsTr("Empty space"), qsTr("Sidebar"), qsTr("Tabs")]
    property string menu: "file"
    property var rows: []        // the menu being edited
    property var drafts: ({})    // menu name → rows, for every menu touched
    property var changed: ({})   // menu name → true when it differs from the file
    readonly property bool dirty: Object.keys(changed).length > 0
    property var actions: []
    property var samples: []
    property int sampleIndex: 0
    property var previewRows: []
    property int selectedRow: -1
    property string message: ""

    signal saved()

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

    function show(context) {
        currentContext = context || {};
        drafts = {};
        changed = {};
        message = "";
        actions = UserActions.installedActions();
        open();
        load(menu);
    }

    function load(name) {
        if (rows.length > 0 || drafts[menu] !== undefined)
            stash();
        menu = name;
        rows = drafts[name] !== undefined ? drafts[name] : flatten(engine.editable(name, actions), 0);
        samples = engine.samples(name, currentContext);
        sampleIndex = 0;
        selectedRow = -1;
        refreshPreview();
    }

    // New objects each time: QML only notices a var property change when
    // the value itself changes.
    function stash() {
        const d = Object.assign({}, drafts);
        d[menu] = rows;
        drafts = d;
    }

    // Escape and the ✕: changes are only lost on purpose.
    function requestClose() {
        if (dirty)
            discardConfirm.open();
        else
            close();
    }

    Shortcut {
        sequence: "Escape"
        enabled: root.opened && !entryEditor.opened && !discardConfirm.opened
        onActivated: root.requestClose()
    }

    onClosed: { rows = []; drafts = {}; changed = {}; }

    // ---- rows ↔ entries ------------------------------------------------------

    function flatten(list, depth) {
        let out = [];
        for (const e of list) {
            const copy = Object.assign({}, e);
            delete copy.children;
            out.push({ e: copy, depth: depth });
            if (e.type === "submenu")
                out = out.concat(flatten(e.children || [], depth + 1));
        }
        return out;
    }

    function entries(list) {
        const top = { children: [] };
        const stack = [top];
        for (const row of (list || rows)) {
            const depth = Math.min(row.depth, stack.length - 1);
            stack.length = depth + 1;
            const node = Object.assign({}, row.e);
            if (node.type === "submenu")
                node.children = [];
            stack[depth].children.push(node);
            if (node.type === "submenu")
                stack.push(node);
        }
        return top.children;
    }

    // One past the last row inside row i (a submenu's items).
    function blockEnd(i) {
        let j = i + 1;
        while (j < rows.length && rows[j].depth > rows[i].depth)
            ++j;
        return j;
    }

    function touch(list) {
        rows = list;
        const c = Object.assign({}, changed);
        c[menu] = true;
        changed = c;
        stash();
        refreshPreview();
    }

    function refreshPreview() {
        const sample = samples[sampleIndex];
        previewRows = sample ? flattenPreview(engine.preview(menu, entries(), sample.context, actions), 0) : [];
    }

    function flattenPreview(list, depth) {
        let out = [];
        for (const e of list) {
            out.push({ e: e, depth: depth });
            if (e.type === "submenu")
                out = out.concat(flattenPreview(e.children || [], depth + 1));
        }
        return out;
    }

    // ---- what the rows can do ----------------------------------------------

    // Moves row `from` (with its items, if a submenu) to the gap before row
    // `gap` (0…rows.length). It goes inside a submenu when dropped right
    // under the submenu's name or among its items.
    function moveBlock(from, gap) {
        const end = blockEnd(from);
        if (gap >= from && gap <= end)
            return false;
        const list = rows.slice();
        const block = list.splice(from, end - from);
        if (gap > from)
            gap -= block.length;
        const above = gap > 0 ? list[gap - 1] : null;
        let depth = !above ? 0 : above.e.type === "submenu" ? above.depth + 1 : above.depth;
        // Three submenus deep at most.
        let reach = 0;
        for (const r of block)
            reach = Math.max(reach, r.depth - block[0].depth + (r.e.type === "submenu" ? 1 : 0));
        depth = Math.max(0, Math.min(depth, 3 - reach));
        const shift = depth - block[0].depth;
        const moved = block.map(r => ({ e: r.e, depth: r.depth + shift }));
        list.splice(gap, 0, ...moved);
        selectedRow = gap;
        touch(list);
        return true;
    }

    function moveUp(i) {
        if (i <= 0)
            return;
        // Above the row (or submenu) before it, at its level.
        let j = i - 1;
        while (j > 0 && rows[j].depth > rows[i].depth)
            --j;
        moveBlock(i, j);
    }

    function moveDown(i) {
        const end = blockEnd(i);
        if (end >= rows.length)
            return;
        moveBlock(i, blockEnd(end));
    }

    // Out of its submenu, to just after it.
    function moveOut(i) {
        const row = rows[i];
        if (row.depth === 0)
            return;
        let p = i - 1;
        while (p >= 0 && rows[p].depth >= row.depth)
            --p;
        if (p < 0)
            return;
        const end = blockEnd(i);
        const list = rows.slice();
        const block = list.splice(i, end - i).map(r => ({ e: r.e, depth: r.depth - 1 }));
        let at = p + 1;
        while (at < list.length && list[at].depth > list[p].depth)
            ++at;
        list.splice(at, 0, ...block);
        selectedRow = at;
        touch(list);
    }

    function toggleHidden(i) {
        const list = rows.slice();
        list[i] = { e: Object.assign({}, list[i].e, { hidden: !list[i].e.hidden }), depth: list[i].depth };
        touch(list);
    }

    function resetRow(i) {
        const e = rows[i].e;
        if (e.type === "builtin") {
            touch(flatten(engine.resetItem(menu, entries(), e.id), 0));
        } else if (e.type === "action") {
            const list = rows.slice();
            list[i] = { e: { type: "action", id: e.id, label: "", defaultLabel: e.defaultLabel, icon: "", hidden: false },
                        depth: list[i].depth };
            touch(list);
        }
    }

    // Separators, commands and submenus are the owner's own: removable. A
    // submenu's items stay, moved up a level.
    function removeRow(i) {
        const list = rows.slice();
        const end = blockEnd(i);
        for (let j = i + 1; j < end; ++j)
            list[j] = { e: list[j].e, depth: list[j].depth - 1 };
        list.splice(i, 1);
        selectedRow = Math.min(i, list.length - 1);
        touch(list);
    }

    function addEntry(entry) {
        const list = rows.slice();
        let at = list.length;
        let depth = 0;
        if (selectedRow >= 0 && selectedRow < list.length) {
            at = blockEnd(selectedRow);
            depth = list[selectedRow].depth;
        } else if (list.length > 0 && list[list.length - 1].e.type === "actions") {
            at = list.length - 1; // above the place for later action files
        }
        list.splice(at, 0, { e: entry, depth: depth });
        selectedRow = at;
        touch(list);
    }

    function replaceEntry(i, entry) {
        const list = rows.slice();
        list[i] = { e: entry, depth: list[i].depth };
        touch(list);
    }

    function resetMenu() {
        touch(flatten(engine.defaults(menu, actions), 0));
    }

    function save() {
        stash();
        for (const name of Object.keys(changed)) {
            const problem = engine.save(name, entries(drafts[name]));
            if (problem !== "") {
                message = problem;
                return false;
            }
        }
        changed = {};
        saved();
        close();
        return true;
    }

    function rowLabel(e) {
        if (e.type === "separator")
            return qsTr("Separator");
        if (e.type === "actions")
            return qsTr("Action files added later go here");
        return e.label !== "" && e.label !== undefined ? e.label : (e.defaultLabel || e.id || "");
    }

    function rowNote(e) {
        const bits = [];
        if (e.type === "builtin" && e.label)
            bits.push(qsTr("was “%1”").arg(e.defaultLabel));
        if (e.type === "command")
            bits.push(e.command);
        if (e.type === "submenu")
            bits.push(qsTr("submenu"));
        if (e.type === "action")
            bits.push(qsTr("action file"));
        if (e.when && Object.keys(e.when).some(k => {
                const v = e.when[k];
                return Array.isArray(v) ? v.length > 0 : v !== "" && v !== undefined;
            }))
            bits.push(qsTr("only sometimes"));
        return bits.join(" · ");
    }

    // ---- layout ----------------------------------------------------------------

    contentItem: ColumnLayout {
        spacing: Sizes.px(10)

        TabBar {
            id: menuTabs
            Layout.fillWidth: true
            currentIndex: root.menuNames.indexOf(root.menu)
            Repeater {
                model: root.menuTitles
                TabButton {
                    required property int index
                    required property string modelData
                    text: modelData + (root.changed[root.menuNames[index]] ? " •" : "")
                    font.pixelSize: Sizes.text(13)
                    font.bold: checked
                    background: Rectangle {
                        color: parent.checked ? Colors.selection : parent.hovered ? Colors.hover : "transparent"
                        radius: Sizes.px(4)
                    }
                    onClicked: root.load(root.menuNames[index])
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: Sizes.px(14)

            // The rows.
            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.preferredWidth: Sizes.px(580)
                color: Colors.window
                border.color: Colors.border
                border.width: Sizes.line
                radius: Colors.radius
                clip: true

                ListView {
                    id: rowList
                    objectName: "menuEditorRows"
                    anchors.fill: parent
                    anchors.margins: Sizes.px(4)
                    model: root.rows.length
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: ScrollBar {}
                    readonly property int rowHeight: Sizes.px(34)
                    property int dragFrom: -1
                    property int dropGap: -1

                    delegate: Rectangle {
                        id: rowItem
                        required property int index
                        readonly property var row: root.rows[index] || ({ e: {}, depth: 0 })
                        readonly property var e: row.e
                        readonly property bool own: e.type === "command" || e.type === "submenu" || e.type === "separator"
                        width: rowList.width - Sizes.px(10)
                        height: rowList.rowHeight
                        radius: Sizes.px(4)
                        color: index === root.selectedRow ? Colors.selection
                             : rowHover.hovered ? Colors.hover : "transparent"
                        opacity: rowList.dragFrom >= 0 && index >= rowList.dragFrom
                                 && index < root.blockEnd(rowList.dragFrom) ? 0.4 : 1

                        HoverHandler { id: rowHover }
                        TapHandler {
                            onTapped: root.selectedRow = rowItem.index
                            onDoubleTapped: if (rowItem.e.type !== "separator" && rowItem.e.type !== "actions")
                                                entryEditor.edit(rowItem.index)
                        }

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: Sizes.px(4)
                            anchors.rightMargin: Sizes.px(4)
                            spacing: Sizes.px(6)

                            // The drag handle.
                            Text {
                                textFormat: Text.PlainText
                                text: "⠿"
                                color: Colors.textDim
                                font.pixelSize: Sizes.text(15)
                                Layout.preferredWidth: Sizes.px(18)
                                horizontalAlignment: Text.AlignHCenter
                                MouseArea {
                                    anchors.fill: parent
                                    anchors.margins: Sizes.px(-4)
                                    cursorShape: Qt.SizeAllCursor
                                    preventStealing: true
                                    onPressed: { rowList.dragFrom = rowItem.index; root.selectedRow = rowItem.index; }
                                    onPositionChanged: mouse => {
                                        const p = mapToItem(rowList.contentItem, mouse.x, mouse.y);
                                        rowList.dropGap = Math.max(0, Math.min(root.rows.length,
                                                                               Math.round(p.y / rowList.rowHeight)));
                                        const v = mapToItem(rowList, mouse.x, mouse.y);
                                        scrollTimer.direction = v.y < rowList.rowHeight ? -1
                                                              : v.y > rowList.height - rowList.rowHeight ? 1 : 0;
                                    }
                                    onReleased: {
                                        scrollTimer.direction = 0;
                                        if (rowList.dropGap >= 0)
                                            root.moveBlock(rowList.dragFrom, rowList.dropGap);
                                        rowList.dragFrom = -1;
                                        rowList.dropGap = -1;
                                    }
                                    onCanceled: { scrollTimer.direction = 0; rowList.dragFrom = -1; rowList.dropGap = -1; }
                                }
                            }

                            Item { Layout.preferredWidth: rowItem.row.depth * Sizes.px(22) }

                            CheckBox {
                                visible: rowItem.e.type !== "separator" && rowItem.e.type !== "actions"
                                checked: !rowItem.e.hidden
                                onToggled: root.toggleHidden(rowItem.index)
                                ToolTip.visible: hovered
                                ToolTip.text: qsTr("Show in the menu")
                                ToolTip.delay: 600
                            }

                            Rectangle {
                                visible: rowItem.e.type === "separator"
                                Layout.preferredWidth: Sizes.px(40)
                                height: Sizes.line
                                color: Colors.textDim
                            }

                            Text {
                                textFormat: Text.PlainText
                                text: (rowItem.e.type === "submenu" ? "▸ " : "") + root.rowLabel(rowItem.e)
                                color: rowItem.e.hidden || rowItem.e.type === "separator" || rowItem.e.type === "actions"
                                       ? Colors.textDim : Colors.text
                                font.pixelSize: Sizes.text(13)
                                font.italic: rowItem.e.type === "actions"
                                font.strikeout: rowItem.e.hidden === true
                                font.bold: rowItem.e.type === "submenu"
                                elide: Text.ElideRight
                                Layout.maximumWidth: rowItem.width * 0.45
                            }

                            Text {
                                textFormat: Text.PlainText
                                text: root.rowNote(rowItem.e)
                                color: Colors.textDim
                                font.pixelSize: Sizes.text(11)
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }

                            ToolButton {
                                visible: rowItem.row.depth > 0
                                text: qsTr("Out")
                                font.pixelSize: Sizes.text(11)
                                onClicked: root.moveOut(rowItem.index)
                                ToolTip.visible: hovered
                                ToolTip.text: qsTr("Take it out of the submenu")
                                ToolTip.delay: 600
                            }
                            ToolButton {
                                visible: rowItem.e.type !== "separator" && rowItem.e.type !== "actions"
                                text: qsTr("Edit")
                                font.pixelSize: Sizes.text(11)
                                onClicked: entryEditor.edit(rowItem.index)
                            }
                            ToolButton {
                                visible: rowItem.e.type === "builtin" || rowItem.e.type === "action"
                                text: qsTr("Reset")
                                font.pixelSize: Sizes.text(11)
                                onClicked: root.resetRow(rowItem.index)
                                ToolTip.visible: hovered
                                ToolTip.text: qsTr("Back to how omanta has it: name, place, shown")
                                ToolTip.delay: 600
                            }
                            ToolButton {
                                visible: rowItem.own
                                text: qsTr("Remove")
                                font.pixelSize: Sizes.text(11)
                                onClicked: root.removeRow(rowItem.index)
                            }
                        }
                    }

                    // Where a dragged row will land.
                    Rectangle {
                        visible: rowList.dropGap >= 0
                        x: 0
                        y: rowList.dropGap * rowList.rowHeight - rowList.contentY - height / 2
                        width: rowList.width - Sizes.px(10)
                        height: Sizes.px(2)
                        color: Colors.accent
                        z: 5
                    }

                    Timer {
                        id: scrollTimer
                        property int direction: 0
                        interval: 30
                        repeat: true
                        running: direction !== 0 && rowList.dragFrom >= 0
                        onTriggered: rowList.contentY = Math.max(0, Math.min(rowList.contentHeight - rowList.height,
                                                                             rowList.contentY + direction * Sizes.px(12)))
                    }
                }
            }

            // The preview.
            ColumnLayout {
                Layout.fillHeight: true
                Layout.fillWidth: true
                Layout.preferredWidth: Sizes.px(360)
                spacing: Sizes.px(8)

                Label {
                    textFormat: Text.PlainText
                    text: qsTr("Preview for")
                    color: Colors.textDim
                    font.pixelSize: Sizes.text(12)
                }
                ComboBox {
                    id: sampleCombo
                    objectName: "menuEditorSample"
                    Layout.fillWidth: true
                    model: root.samples.map(s => s.label)
                    currentIndex: root.sampleIndex
                    font.pixelSize: Sizes.text(13)
                    onActivated: index => { root.sampleIndex = index; root.refreshPreview(); }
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
                        id: previewList
                        objectName: "menuEditorPreview"
                        anchors.fill: parent
                        anchors.margins: Sizes.px(6)
                        model: root.previewRows.length
                        boundsBehavior: Flickable.StopAtBounds
                        ScrollBar.vertical: ScrollBar {}
                        delegate: Item {
                            id: previewItem
                            required property int index
                            readonly property var row: root.previewRows[index] || ({ e: {}, depth: 0 })
                            readonly property var e: row.e
                            width: previewList.width - Sizes.px(8)
                            height: e.type === "separator" ? Sizes.px(9)
                                  : e.runs ? Sizes.px(42) : Sizes.px(26)

                            Rectangle {
                                visible: previewItem.e.type === "separator"
                                anchors.verticalCenter: parent.verticalCenter
                                x: previewItem.row.depth * Sizes.px(16)
                                width: parent.width - x
                                height: Sizes.line
                                color: Colors.border
                            }
                            Column {
                                visible: previewItem.e.type !== "separator"
                                x: Sizes.px(8) + previewItem.row.depth * Sizes.px(16)
                                width: parent.width - x
                                anchors.verticalCenter: parent.verticalCenter
                                Text {
                                    textFormat: Text.PlainText
                                    width: parent.width
                                    text: (previewItem.e.label || "") + (previewItem.e.type === "submenu" ? "  ›" : "")
                                    color: previewItem.e.sometimes ? Colors.textDim : Colors.text
                                    font.italic: previewItem.e.sometimes === true
                                    font.pixelSize: Sizes.text(13)
                                    elide: Text.ElideRight
                                }
                                Text {
                                    visible: !!previewItem.e.runs
                                    textFormat: Text.PlainText
                                    width: parent.width
                                    text: qsTr("runs: %1").arg(previewItem.e.runs || "")
                                    color: Colors.textDim
                                    font.pixelSize: Sizes.text(11)
                                    font.family: "monospace"
                                    elide: Text.ElideMiddle
                                }
                            }
                        }
                    }
                }
                Text {
                    Layout.fillWidth: true
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    color: Colors.textDim
                    font.pixelSize: Sizes.text(11)
                    text: qsTr("Items in italics show only when they apply (your settings, templates, installed apps, the file's type). Submenu items are indented.")
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: Sizes.px(6)

            Button {
                text: qsTr("Add Command…")
                onClicked: entryEditor.create("command")
            }
            Button {
                text: qsTr("Add Submenu…")
                onClicked: entryEditor.create("submenu")
            }
            Button {
                text: qsTr("Add Separator")
                onClicked: root.addEntry({ type: "separator" })
            }
            Button {
                text: qsTr("Move Up")
                enabled: root.selectedRow > 0
                onClicked: root.moveUp(root.selectedRow)
            }
            Button {
                text: qsTr("Move Down")
                enabled: root.selectedRow >= 0 && root.blockEnd(root.selectedRow) < root.rows.length
                onClicked: root.moveDown(root.selectedRow)
            }
            Item { Layout.fillWidth: true }
            Button {
                text: qsTr("Reset This Menu")
                onClicked: root.resetMenu()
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
                  ? qsTr("%1. Saving here replaces the file; the old one is kept as menus.toml.bak.").arg(root.engine.problem)
                  : qsTr("Saving writes ~/.config/crow-files/menus.toml and keeps the previous file as menus.toml.bak.")
        }
    }

    footer: DialogButtonBox {
        Button {
            text: qsTr("Cancel")
            onClicked: root.requestClose()
        }
        Button {
            objectName: "menuEditorSave"
            text: qsTr("Save")
            enabled: root.dirty
            highlighted: true
            onClicked: root.save()
        }
    }

    ConfirmDialog {
        id: discardConfirm
        objectName: "menuEditorDiscard"
        message: qsTr("Discard your changes to the menus?")
        confirmText: qsTr("Discard")
        onConfirmed: root.close()
    }

    // ---- one entry's details -------------------------------------------------

    Dialog {
        id: entryEditor
        objectName: "menuEntryEditor"

        anchors.centerIn: Overlay.overlay
        margins: Sizes.px(8)
        clip: true
        width: Sizes.fit(560, Overlay.overlay ? Overlay.overlay.width : 0)
        height: Math.min(implicitHeight, Overlay.overlay ? Overlay.overlay.height - Sizes.px(40) : implicitHeight)
        modal: true
        closePolicy: Popup.CloseOnEscape

        property int index: -1      // -1: a new entry
        property var entry: ({})
        readonly property string type: entry.type || ""
        readonly property bool isCommand: type === "command"
        readonly property bool isSubmenu: type === "submenu"
        property string problem: ""

        title: index < 0 ? (isCommand ? qsTr("New Command") : qsTr("New Submenu"))
             : isCommand ? qsTr("Command") : isSubmenu ? qsTr("Submenu") : root.rowLabel(entry)

        function listText(v) {
            return Array.isArray(v) ? v.join(", ") : (v || "");
        }
        function listOf(text) {
            return text.split(",").map(s => s.trim()).filter(s => s !== "");
        }

        function create(type) {
            index = -1;
            entry = { type: type, label: "", icon: "", hidden: false, command: "",
                      terminal: false, confirm: false, refresh: false, each: false };
            fill();
            open();
        }

        function edit(i) {
            index = i;
            entry = Object.assign({}, root.rows[i].e);
            fill();
            open();
        }

        function fill() {
            problem = "";
            const w = entry.when || {};
            labelField.text = entry.label || "";
            iconField.text = entry.icon || "";
            commandField.text = entry.command || "";
            terminalBox.checked = !!entry.terminal;
            confirmBox.checked = !!entry.confirm;
            refreshBox.checked = !!entry.refresh;
            eachBox.checked = !!entry.each;
            extensionField.text = listText(w.extension);
            mimeField.text = listText(w.mime);
            pathField.text = listText(w.path);
            const loc = w.location || [];
            localBox.checked = loc.indexOf("local") >= 0;
            nasBox.checked = loc.indexOf("nas") >= 0;
            driveBox.checked = loc.indexOf("drive") >= 0;
            kindCombo.currentIndex = Math.max(0, ["", "file", "folder"].indexOf(w.kind || ""));
            selectionField.text = w.selection || "";
            requiresField.text = listText(w.requires);
            sectionField.text = listText(w.section);
        }

        function accept2() {
            const label = labelField.text.trim();
            if ((isCommand || isSubmenu) && label === "") {
                problem = isCommand ? qsTr("A command needs a name to show in the menu.") : qsTr("A submenu needs a name.");
                return;
            }
            if (isCommand && commandField.text.trim() === "") {
                problem = qsTr("Type the command to run, for example: gimp %f");
                return;
            }
            const sel = selectionField.text.trim();
            if (sel !== "" && !/^(none|one|many|any|\d+|>=\d+|<=\d+|>\d+|<\d+)$/.test(sel)) {
                problem = qsTr("Selected items: leave empty, or write one, many, a number, or like >=2.");
                return;
            }
            const loc = [];
            if (localBox.checked) loc.push("local");
            if (nasBox.checked) loc.push("nas");
            if (driveBox.checked) loc.push("drive");
            const when = {
                extension: listOf(extensionField.text), mime: listOf(mimeField.text), path: listOf(pathField.text),
                location: loc, kind: ["", "file", "folder"][kindCombo.currentIndex], selection: sel,
                requires: listOf(requiresField.text), section: listOf(sectionField.text).map(s => s.toLowerCase())
            };
            const e = Object.assign({}, entry, {
                label: label, icon: iconField.text.trim(), when: when
            });
            if (isCommand) {
                e.command = commandField.text.trim();
                e.terminal = terminalBox.checked;
                e.confirm = confirmBox.checked;
                e.refresh = refreshBox.checked;
                e.each = eachBox.checked;
            }
            if (index < 0)
                root.addEntry(e);
            else
                root.replaceEntry(index, e);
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

        contentItem: ScrollView {
            id: entryScroll
            contentWidth: availableWidth
            implicitHeight: form.implicitHeight

            GridLayout {
                id: form
                width: entryScroll.availableWidth
                columns: 2
                columnSpacing: Sizes.px(10)
                rowSpacing: Sizes.px(6)

                Label { textFormat: Text.PlainText; text: qsTr("Name"); color: Colors.text }
                TextField {
                    id: labelField
                    objectName: "entryLabel"
                    Layout.fillWidth: true
                    placeholderText: entryEditor.entry.defaultLabel || ""
                }
                Label { textFormat: Text.PlainText; text: qsTr("Icon"); color: Colors.text }
                TextField {
                    id: iconField
                    Layout.fillWidth: true
                    placeholderText: qsTr("icon name, e.g. document-print-symbolic")
                }

                Label { textFormat: Text.PlainText; visible: entryEditor.isCommand; text: qsTr("Command"); color: Colors.text }
                TextField {
                    id: commandField
                    objectName: "entryCommand"
                    visible: entryEditor.isCommand
                    Layout.fillWidth: true
                    font.family: "monospace"
                    placeholderText: "gimp %f"
                }
                Item { visible: entryEditor.isCommand; width: 1; height: 1 }
                Text {
                    visible: entryEditor.isCommand
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    textFormat: Text.PlainText
                    color: Colors.textDim
                    font.pixelSize: Sizes.text(11)
                    text: qsTr("%f the selected files · %n their names · %d the folder. Quotes work as in a terminal; for pipes and the like use sh -c '…'.")
                }
                Item { visible: entryEditor.isCommand; width: 1; height: 1 }
                Flow {
                    visible: entryEditor.isCommand
                    Layout.fillWidth: true
                    spacing: Sizes.px(8)
                    CheckBox { id: terminalBox; text: qsTr("Run in a terminal") }
                    CheckBox { id: confirmBox; text: qsTr("Ask first") }
                    CheckBox { id: refreshBox; text: qsTr("Refresh the folder after") }
                    CheckBox { id: eachBox; text: qsTr("Once per item") }
                }

                Label {
                    textFormat: Text.PlainText
                    Layout.columnSpan: 2
                    Layout.topMargin: Sizes.px(8)
                    text: qsTr("Show only when… (leave empty for always)")
                    color: Colors.text
                    font.bold: true
                }
                Label { textFormat: Text.PlainText; text: qsTr("Extensions"); color: Colors.text }
                TextField { id: extensionField; objectName: "entryExtensions"; Layout.fillWidth: true; placeholderText: "jpg, png" }
                Label { textFormat: Text.PlainText; text: qsTr("File types"); color: Colors.text }
                TextField { id: mimeField; Layout.fillWidth: true; placeholderText: "image/*, application/pdf" }
                Label { textFormat: Text.PlainText; text: qsTr("Folders"); color: Colors.text }
                TextField { id: pathField; Layout.fillWidth: true; placeholderText: "~/Pictures/**" }
                Label { textFormat: Text.PlainText; text: qsTr("Where"); color: Colors.text }
                Row {
                    spacing: Sizes.px(8)
                    CheckBox { id: localBox; text: qsTr("This computer") }
                    CheckBox { id: nasBox; text: qsTr("NAS") }
                    CheckBox { id: driveBox; text: qsTr("Google Drive") }
                }
                Label { textFormat: Text.PlainText; text: qsTr("Files or folders"); color: Colors.text }
                ComboBox {
                    id: kindCombo
                    model: [qsTr("Either"), qsTr("Files only"), qsTr("Folders only")]
                }
                Label { textFormat: Text.PlainText; text: qsTr("Selected items"); color: Colors.text }
                TextField { id: selectionField; Layout.fillWidth: true; placeholderText: qsTr("one, many, 3, >=2 …") }
                Label { textFormat: Text.PlainText; text: qsTr("Needs programs"); color: Colors.text }
                TextField { id: requiresField; Layout.fillWidth: true; placeholderText: "gimp, ffmpeg" }
                Label { textFormat: Text.PlainText; visible: root.menu === "sidebar"; text: qsTr("Sidebar part"); color: Colors.text }
                TextField {
                    id: sectionField
                    visible: root.menu === "sidebar"
                    Layout.fillWidth: true
                    placeholderText: "places, bookmarks, devices, network"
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
        }

        footer: DialogButtonBox {
            Button {
                text: qsTr("Cancel")
                onClicked: entryEditor.close()
            }
            Button {
                objectName: "entryOk"
                text: entryEditor.index < 0 ? qsTr("Add") : qsTr("Done")
                highlighted: true
                onClicked: entryEditor.accept2()
            }
        }
    }
}
