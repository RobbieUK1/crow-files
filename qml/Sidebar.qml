import QtQuick
import QtQuick.Controls
import Omanta.Runtime

// The places sidebar: user folders, devices, bookmarks, network. Every colour
// comes from Colors, so it wears the active Omarchy theme like the rest of
// the app — flat surfaces, subtle borders, the accent only where it means
// something.
Rectangle {
    id: root

    // The location the window is showing, for highlighting the matching row.
    property string currentLocation: ""

    // The window's Mounter — volumes that need credentials ask through it.
    property Mounter mounter: null

    // In the file chooser: places to pick from, nothing more — no Trash, no
    // drops, no row menu, no operations indicator.
    property bool picker: false

    signal navigateRequested(string location)
    signal mountError(string name, string message)
    // Files were dropped on a row; the window decides what that means
    // (Trash trashes, anywhere else transfers).
    signal dropRequested(var urls, string location)
    signal openInNewTabRequested(string location)
    // The window owns the confirm dialog; emptying is never one click.
    signal emptyTrashRequested()
    signal crowRemoveNetworkDriveRequested(string id, string name) // crow-files: phase 8
    signal crowEditNetworkDriveRequested(string id) // crow-files: phase 8
    // crow-files: one of the owner's menus.toml commands chosen in the row menu
    signal crowCommandRequested(var entry, var context)
    // crow-files: a saved search from sidebar.toml was clicked:
    // { folder, text, type, changed, subfolders }
    signal crowSearchRequested(var search)
    // The operations popover closed; the window hands the keyboard back —
    // the same contract every dialog honours (see the Phase 3 findings).
    signal opsPopoverClosed()

    function isBookmarked(location) {
        return places.isBookmarked(location);
    }

    // Bookmark the folder or drop the bookmark — Ctrl+D in the window.
    function toggleBookmark(location) {
        if (places.isBookmarked(location))
            places.removeBookmark(location);
        else
            places.addBookmark(location);
    }

    // Bookmark reorder mode: entered by holding a bookmark (or from its
    // menu), left by a press anywhere else or Escape — both window-side.
    property bool reorderMode: false
    onVisibleChanged: if (!visible) reorderMode = false
    // Reordering takes no file drops, so a placeholder left up by a drag
    // that is still settling goes as the mode opens.
    onReorderModeChanged: if (reorderMode) dragEnded()

    // Whether a point in `item`'s coordinates lands on a bookmark row, so
    // the window's press-outside catcher can let those presses through.
    function isOverBookmark(item, x, y) {
        const inList = item.mapToItem(list, x, y);
        if (inList.x < 0 || inList.y < 0 || inList.x >= list.width || inList.y >= list.height)
            return false;
        const inContent = item.mapToItem(list.contentItem, x, y);
        const row = list.itemAt(inContent.x, inContent.y);
        return row !== null && row.bookmark === true;
    }

    implicitWidth: Sizes.px(200)
    color: Colors.chrome

    PlacesModel {
        id: places
        mounter: root.mounter
    }

    // crow-files: what the sidebar shows is places as sidebar.toml arranges
    // it (crow/app/SidebarLayout.h). Rows keep their PlacesModel row as
    // `sourceRow`, which mount, eject and reordering use.
    readonly property var shown: Platform.crowSidebar.model(places)

    // Model count published for the UI verification script.
    readonly property int placesCount: places.count
    // Whether the New Bookmark row is up — for the same scripts.
    readonly property bool bookmarkDropTarget: places.bookmarkDropTarget

    // ---- dropping a folder to bookmark it ----------------------------------
    //
    // While a drag carrying folders that are not yet bookmarked hovers the
    // sidebar, the model shows a "New Bookmark" row at the end of the
    // Bookmarks section; dropping on it bookmarks them. The folders are worked
    // out as the drag comes in; rows report arrivals and departures, and a
    // short settle keeps the placeholder from flickering as the pointer
    // crosses from one row to the next (each hop is an exit then an enter).
    property var pendingBookmarks: []

    function dragArrived(drag) {
        dragSettle.stop();
        pendingBookmarks = places.bookmarkable(Platform.locationsFromUrls(drag.urls));
        places.bookmarkDropTarget = pendingBookmarks.length > 0;
    }

    function dragLeft() {
        dragSettle.restart();
    }

    function dragEnded() {
        dragSettle.stop();
        places.bookmarkDropTarget = false;
        pendingBookmarks = [];
    }

    function bookmarkLabel() {
        return pendingBookmarks.length === 1
             ? qsTr("Bookmark “%1”").arg(Platform.baseName(pendingBookmarks[0]))
             : qsTr("Bookmark %1 folders").arg(pendingBookmarks.length);
    }

    Timer {
        id: dragSettle
        interval: 150
        onTriggered: root.dragEnded()
    }

    Connections {
        target: places
        function onMounted(location) {
            root.navigateRequested(location);
        }
        function onMountFailed(name, message) {
            root.mountError(name, message);
        }
    }

    // The gaps between rows and the empty space below them. Behind the list,
    // so a row's own DropArea wins where they overlap; a drop here does
    // nothing, but a drag passing over it keeps the bookmark placeholder up.
    DropArea {
        id: backdrop

        anchors.fill: list
        // A held bookmark is a drag too: in reorder mode nothing here reads
        // it, so it never raises a New Bookmark row for itself.
        enabled: !root.picker && !root.reorderMode
        onEntered: drag => root.dragArrived(drag)
        onExited: root.dragLeft()
        onDropped: drop => {
            root.dragEnded();
            drop.accepted = false;
        }
    }

    ListView {
        id: list

        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: opsArea.top
        anchors.topMargin: Sizes.px(6)
        anchors.bottomMargin: Sizes.px(6)
        anchors.leftMargin: Sizes.px(6)
        anchors.rightMargin: Sizes.px(6)
        clip: true
        model: root.shown // crow-files
        boundsBehavior: Flickable.StopAtBounds
        // A held bookmark's drag must not turn into a flick.
        interactive: !root.reorderMode

        // Nautilus draws no section headers — just a hairline between the
        // fixed places, the bookmarks and the devices. Same here.
        // crow-files: sections are sidebar.toml's (`group`); a named one gets
        // a header that folds it away when clicked.
        section.property: "group"
        section.delegate: Item {
            id: sectionHead

            required property string section
            readonly property var info: root.shown.revision >= 0 ? root.shown.sectionInfo(section) : ({})

            objectName: "crowSectionHeader"
            width: list.width
            height: info.header ? Sizes.px(26) : info.first ? Sizes.px(4) : Sizes.px(15)

            Rectangle {
                visible: !sectionHead.info.header && !sectionHead.info.first
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.verticalCenter: parent.verticalCenter
                width: list.width - Sizes.px(16)
                height: Sizes.px(1)
                color: Colors.border
            }

            Text {
                textFormat: Text.PlainText
                visible: sectionHead.info.header === true
                anchors.left: parent.left
                anchors.leftMargin: Sizes.px(8)
                anchors.right: parent.right
                anchors.rightMargin: Sizes.px(8)
                anchors.bottom: parent.bottom
                anchors.bottomMargin: Sizes.px(4)
                text: (sectionHead.info.folded ? "▸ " : "▾ ") + (sectionHead.info.title || "")
                color: headMouse.containsMouse ? Colors.text : Colors.textDim
                font.pixelSize: Sizes.text(11)
                font.bold: true
                elide: Text.ElideRight
            }

            MouseArea {
                id: headMouse
                anchors.fill: parent
                enabled: sectionHead.info.header === true
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: root.shown.toggleFolded(sectionHead.section)
            }
        }

        // Reordering slides the other bookmarks aside as the held one passes.
        move: Transition {
            NumberAnimation { property: "y"; duration: 120; easing.type: Easing.OutCubic }
        }
        moveDisplaced: Transition {
            NumberAnimation { property: "y"; duration: 120; easing.type: Easing.OutCubic }
        }

        // An Item, not a Rectangle: the surface is `tile` below, which lifts
        // out of the row to follow the pointer while the bookmark is held.
        delegate: Item {
            id: row

            required property int index
            required property string name
            required property string location
            required property string iconSource
            required property string section
            required property bool mountable
            required property bool ejectable
            required property bool placeholder
            // crow-files: from sidebar.toml (see `shown`)
            required property int sourceRow
            required property bool folded
            required property var search
            required property bool separator // crow-files: a line from sidebar.toml, not a place
            readonly property bool savedSearch: search && search.folder !== undefined

            // The placeholder sits in the Bookmarks section but has no line
            // in the file, so it is never reordered.
            readonly property bool bookmark: section === "Bookmarks" && !placeholder
            readonly property bool current: location !== "" && location === root.currentLocation && !savedSearch // crow-files
            // This bookmark is the one being dragged into a new place.
            property bool held: false
            // Recent is read-only and Network is not a folder; everywhere
            // else with a location can take a drop — dropping on Starred
            // stars, on Trash trashes, elsewhere transfers (Nautilus's rules).
            // The New Bookmark placeholder exists only to be dropped on.
            // Reordering takes no file drops, so nothing transfers or gets
            // bookmarked by accident.
            readonly property bool droppable: !root.picker && !root.reorderMode && !savedSearch && !separator // crow-files
                                              && (placeholder
                                              || (location !== ""
                                                  && location !== "recent:///"
                                                  && location !== "network:///"))

            // ListView places its delegates at x 0 and ignores a delegate's
            // own x, so the 6px inset on each side lives on the view instead.
            width: list.width
            visible: !(root.picker && location === "trash:///") && !folded
            height: !visible ? 0 : separator ? Sizes.px(11) : Sizes.px(30) // crow-files
            // Only the bookmarks are live while reordering.
            opacity: root.reorderMode && !bookmark ? 0.4 : 1

            // What the hint under the drag image should say for this row.
            function dragHover(drag) {
                if (row.placeholder)
                    DragDrop.hoverFixed(rowDrop, drag, root.bookmarkLabel());
                else if (row.location === "trash:///")
                    DragDrop.hoverFixed(rowDrop, drag, qsTr("Move to Trash"));
                else if (row.location === "starred:///")
                    DragDrop.hoverFixed(rowDrop, drag, qsTr("Star"));
                else
                    DragDrop.hover(rowDrop, drag, row.location, row.name);
            }

            DropArea {
                id: rowDrop

                anchors.fill: parent
                enabled: row.droppable
                onEntered: drag => {
                    root.dragArrived(drag);
                    row.dragHover(drag);
                }
                onPositionChanged: drag => row.dragHover(drag)
                onExited: {
                    root.dragLeft();
                    DragDrop.leave(rowDrop);
                }
                onDropped: drop => {
                    DragDrop.leave(rowDrop);
                    if (row.placeholder) {
                        for (const folder of root.pendingBookmarks)
                            places.addBookmark(folder);
                    } else {
                        root.dropRequested(drop.urls, row.location);
                    }
                    root.dragEnded();
                    drop.accept();
                }
            }

            // The held bookmark passing over this one swaps them; the file
            // is written once, when it is let go.
            DropArea {
                anchors.fill: parent
                keys: ["omanta-bookmark"]
                enabled: row.bookmark && root.reorderMode
                onEntered: drag => {
                    if (drag.source !== row)
                        places.moveBookmark(drag.source.sourceRow, row.sourceRow);
                }
            }

            // crow-files: a separator line (sidebar.toml), drawn like the
            // hairline between unnamed sections.
            Rectangle {
                objectName: "crowSidebarSeparator"
                visible: row.separator
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.verticalCenter: parent.verticalCenter
                width: row.width - Sizes.px(16)
                height: Sizes.px(1)
                color: Colors.border
            }

            Rectangle {
                id: tile
                visible: !row.separator // crow-files

                // Outlined while a drag hovers it, and for every bookmark in
                // reorder mode; the placeholder keeps its own quiet border.
                readonly property bool outlined: rowDrop.containsDrag
                                                 || (row.bookmark && root.reorderMode)

                width: row.width
                height: row.height
                radius: Colors.radius
                color: row.current ? Colors.selection
                     : rowDrop.containsDrag ? Colors.hover
                     : rowMouse.containsMouse || row.held ? Colors.hover : "transparent"
                // The placeholder is outlined so it reads as a slot, not a place.
                border.color: outlined ? Colors.accent
                            : row.placeholder ? Colors.border : "transparent"
                border.width: outlined || row.placeholder ? Sizes.px(1) : 0

                Drag.active: row.held
                Drag.source: row
                Drag.keys: ["omanta-bookmark"]
                Drag.hotSpot.x: width / 2
                Drag.hotSpot.y: height / 2

                // Lifted out of the row while held, so it follows the pointer
                // above its neighbours; let go, it settles into its new slot.
                states: State {
                    when: row.held
                    ParentChange { target: tile; parent: list }
                    PropertyChanges { target: tile; z: 10 }
                }

                // Fills across while a bookmark is held, so the wait for
                // reorder mode reads as progress rather than a stuck click.
                Rectangle {
                    id: holdFill

                    anchors.left: parent.left
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    width: 0
                    radius: Colors.radius
                    color: Colors.accent
                    opacity: 0.25
                    visible: width > 0

                    NumberAnimation {
                        target: holdFill
                        property: "width"
                        from: 0
                        to: tile.width
                        duration: rowMouse.pressAndHoldInterval
                        running: row.bookmark && !root.picker && !root.reorderMode && rowMouse.pressed
                                 && (rowMouse.pressedButtons & Qt.LeftButton)
                        onStopped: holdFill.width = 0
                    }
                }

                Image {
                    id: icon

                    anchors.left: parent.left
                    anchors.leftMargin: Sizes.px(8)
                    anchors.verticalCenter: parent.verticalCenter
                    source: Colors.tint(row.iconSource,
                                        row.current ? Colors.selectionText
                                        : row.placeholder && rowDrop.containsDrag ? Colors.accent
                                        : Colors.textDim)
                    sourceSize: Qt.size(Sizes.px(16), Sizes.px(16))
                    opacity: row.mountable ? 0.6 : 1
                }

                Text {
                    textFormat: Text.PlainText
                    anchors.left: icon.right
                    anchors.leftMargin: Sizes.px(8)
                    anchors.right: crowBadge.visible ? crowBadge.left
                                 : ejectButton.visible ? ejectButton.left : parent.right
                    anchors.rightMargin: Sizes.px(6)
                    anchors.verticalCenter: parent.verticalCenter
                    text: row.name
                    color: row.current ? Colors.selectionText
                         : row.mountable || row.placeholder ? Colors.textDim : Colors.text
                    font.pixelSize: Sizes.text(13)
                    elide: Text.ElideRight
                }

                // crow-files: Drive/NAS reachability and thumbnail progress
                // (crow/app/SidebarStatus.h): "•" reachable, "offline",
                // "42%" thumbnails being made; the tooltip says more.
                Text {
                    id: crowBadge

                    readonly property var status: Platform.crowStatusRevision >= 0
                                                  ? Platform.crowStatus(row.location) : ({})
                    textFormat: Text.PlainText
                    anchors.right: ejectButton.visible ? ejectButton.left : parent.right
                    anchors.rightMargin: ejectButton.visible ? Sizes.px(6) : Sizes.px(8)
                    anchors.verticalCenter: parent.verticalCenter
                    visible: text !== "" && !row.placeholder
                    text: status.badge || ""
                    color: status.level === "offline" ? Colors.error
                         : row.current ? Colors.selectionText : Colors.textDim
                    opacity: status.level === "ok" ? 0.6 : 1
                    font.pixelSize: Sizes.text(11)

                    HoverHandler { id: crowBadgeHover }
                    // Anywhere on the row, not only over the small mark.
                    ToolTip.visible: (crowBadgeHover.hovered || rowMouse.containsMouse) && !row.held
                                     && (crowBadge.status.tooltip || "") !== ""
                    ToolTip.text: crowBadge.status.tooltip || ""
                    ToolTip.delay: 600
                }

                Text {
                    textFormat: Text.PlainText
                    id: ejectButton

                    anchors.right: parent.right
                    anchors.rightMargin: Sizes.px(8)
                    anchors.verticalCenter: parent.verticalCenter
                    visible: row.ejectable
                    text: "⏏"
                    color: ejectMouse.containsMouse ? Colors.accent : Colors.textDim
                    font.pixelSize: Sizes.text(12)

                    MouseArea {
                        id: ejectMouse
                        anchors.fill: parent
                        anchors.margins: Sizes.px(-6)
                        hoverEnabled: true
                        onClicked: places.eject(row.sourceRow)
                    }
                }
            }

            // Stays with the row while the tile is lifted, keeping the grab
            // for the whole drag.
            MouseArea {
                id: rowMouse

                anchors.fill: parent
                anchors.rightMargin: row.ejectable ? Sizes.px(24) : 0
                // The placeholder is a drop target only; a click does nothing.
                // crow-files: nor does a separator line.
                enabled: !row.placeholder && !row.separator
                hoverEnabled: !row.placeholder && !row.separator
                acceptedButtons: Qt.LeftButton | Qt.MiddleButton | Qt.RightButton
                pressAndHoldInterval: Settings.bookmarkHoldSeconds * 1000
                drag.target: row.held ? tile : undefined
                drag.axis: Drag.YAxis
                drag.minimumY: 0
                drag.maximumY: list.height - row.height

                function letGo() {
                    if (!row.held)
                        return;
                    row.held = false;
                    places.saveBookmarkOrder();
                }

                onPressed: mouse => {
                    if (root.reorderMode && row.bookmark && mouse.button === Qt.LeftButton)
                        row.held = true;
                }
                // Holding a bookmark enters reorder mode with that one already
                // in hand. Anything else lets go as a normal click. Not in the
                // file picker: nothing there would end the mode again.
                onPressAndHold: mouse => {
                    if (root.picker || root.reorderMode || !row.bookmark
                            || mouse.button !== Qt.LeftButton) {
                        mouse.accepted = false;
                        return;
                    }
                    root.reorderMode = true;
                    row.held = true;
                }
                onReleased: letGo()
                onCanceled: letGo()
                onClicked: mouse => {
                    if (root.reorderMode)
                        return;
                    if (mouse.button === Qt.RightButton) {
                        if (root.picker)
                            return;
                        rowMenu.rowLocation = row.location;
                        rowMenu.rowSection = row.section;
                        rowMenu.crowRowName = row.name; // crow-files
                        if (Platform.crowControl) Platform.crowControl.networkDrives.refresh(); // crow-files
                        rowMenu.popup();
                    } else if (mouse.button === Qt.MiddleButton) {
                        if (!root.picker && row.location !== "" && row.location !== "network:///")
                            root.openInNewTabRequested(row.location);
                    } else if (row.savedSearch) { // crow-files
                        if (root.picker)
                            root.navigateRequested(row.location);
                        else
                            root.crowSearchRequested(row.search);
                    } else if (row.location !== "") {
                        root.navigateRequested(row.location);
                    } else if (row.mountable) {
                        places.mount(row.sourceRow);
                    }
                }
            }
        }
    }

    // Nautilus 50's operations indicator: progress lives at the bottom of the
    // sidebar — one row per operation, a pie that fills as it runs beside a
    // live short status ("Copying “name”"). Click for the per-operation
    // popover; the whole thing lingers a few seconds once the queue drains,
    // and pulses the accent when an operation starts.
    Item {
        id: opsArea

        readonly property bool hasOps: FileOperations.operations.length > 0
        property bool linger: false

        onHasOpsChanged: {
            if (hasOps) {
                opsLinger.stop();
                linger = false;
                attention.restart();
            } else {
                linger = true;
                opsLinger.restart();
            }
        }

        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.rightMargin: Sizes.px(1) // stay clear of the separating hairline
        visible: !root.picker && (hasOps || linger || opsPopover.visible)
        height: visible ? opsColumn.height + Sizes.px(14) : 0

        Timer {
            id: opsLinger
            interval: 4000
            onTriggered: opsArea.linger = false
        }

        Rectangle {
            anchors.fill: parent
            anchors.topMargin: Sizes.px(1)
            color: opsPopover.visible ? Colors.selection
                 : opsMouse.containsMouse ? Colors.hover : "transparent"
        }

        // The attention pulse, over the hover wash and under the rows.
        Rectangle {
            id: attentionWash
            anchors.fill: parent
            anchors.topMargin: Sizes.px(1)
            color: Colors.accent
            opacity: 0
        }

        SequentialAnimation {
            id: attention
            loops: 2
            NumberAnimation {
                target: attentionWash; property: "opacity"
                from: 0; to: 0.3; duration: 220
            }
            NumberAnimation {
                target: attentionWash; property: "opacity"
                from: 0.3; to: 0; duration: 220
            }
        }

        // The hairline separating the indicator from the places above it.
        Rectangle {
            anchors.top: parent.top
            width: parent.width
            height: Sizes.px(1)
            color: Colors.border
        }

        Column {
            id: opsColumn

            anchors.left: parent.left
            anchors.right: parent.right
            anchors.leftMargin: Sizes.px(10)
            anchors.rightMargin: Sizes.px(10)
            anchors.verticalCenter: parent.verticalCenter
            spacing: Sizes.px(3)

            // The drained state: full pie, past-tense line, then gone.
            Row {
                visible: !opsArea.hasOps
                spacing: Sizes.px(8)
                OpsPie { fraction: 1; done: true }
                Text {
                    textFormat: Text.PlainText
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("Operations complete")
                    color: Colors.textDim
                    font.pixelSize: Sizes.text(12)
                }
            }

            Repeater {
                model: FileOperations.operations

                Row {
                    required property var modelData

                    width: opsColumn.width
                    spacing: Sizes.px(8)

                    OpsPie {
                        fraction: modelData.state === "running" ? modelData.progress : 0
                        done: false
                    }

                    Text {
                        textFormat: Text.PlainText
                        anchors.verticalCenter: parent.verticalCenter
                        width: parent.width - Sizes.px(22)
                        text: modelData.shortStatus
                        color: modelData.state === "running" ? Colors.text : Colors.textDim
                        font.pixelSize: Sizes.text(12)
                        elide: Text.ElideMiddle
                    }
                }
            }
        }

        MouseArea {
            id: opsMouse
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: opsPopover.visible ? opsPopover.close() : opsPopover.open()
        }

        ToolTip.visible: opsMouse.containsMouse && !opsPopover.visible
        ToolTip.text: qsTr("File operations")
        ToolTip.delay: 600

        // The detail popover, above the indicator: per-operation rows with a
        // progress bar, the current file with byte/rate details and the time
        // estimate, and a per-operation cancel.
        Popup {
            id: opsPopover

            x: Sizes.px(6)
            y: -height - Sizes.px(8)
            width: Sizes.px(340)
            padding: Sizes.px(14)
            // Take the keyboard while open, like a GTK popover: without
            // focus, CloseOnEscape never fires and Escape cannot reach it —
            // the popover became unclosable from the keyboard and the window
            // shortcuts stayed half-dead behind it (found by the mouse
            // checklist, 2026-08-09).
            focus: true
            onClosed: root.opsPopoverClosed()
            background: Rectangle {
                color: Colors.chrome
                border.color: Colors.border
                border.width: Sizes.line
                radius: Colors.radius
            }

            contentItem: Column {
                spacing: Sizes.px(12)

                Text {
                    textFormat: Text.PlainText
                    visible: FileOperations.operations.length === 0
                    text: qsTr("All operations complete")
                    color: Colors.textDim
                    font.pixelSize: Sizes.text(12)
                }

                Repeater {
                    model: FileOperations.operations

                    Column {
                        required property var modelData

                        width: Sizes.px(340) - Sizes.px(28)
                        spacing: Sizes.px(4)

                        Row {
                            width: parent.width
                            spacing: Sizes.px(6)

                            Text {
                                textFormat: Text.PlainText
                                width: parent.width - Sizes.px(22)
                                text: modelData.state === "queued"
                                      ? modelData.label + qsTr(" — waiting")
                                      : modelData.label
                                color: Colors.text
                                font.pixelSize: Sizes.text(12)
                                elide: Text.ElideRight
                            }

                            // Per-operation cancel: interrupts the
                            // running one, drops a queued one.
                            Text {
                                textFormat: Text.PlainText
                                text: "✕"
                                color: cancelOneMouse.containsMouse
                                       ? Colors.text : Colors.textDim
                                font.pixelSize: Sizes.text(12)

                                MouseArea {
                                    id: cancelOneMouse
                                    anchors.fill: parent
                                    anchors.margins: Sizes.px(-4)
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: FileOperations.cancelOperation(modelData.id)
                                }
                            }
                        }

                        Rectangle {
                            width: parent.width
                            height: Sizes.px(4)
                            radius: Sizes.px(2)
                            color: Colors.border
                            visible: modelData.state === "running"

                            Rectangle {
                                width: parent.width * modelData.progress
                                height: parent.height
                                radius: Sizes.px(2)
                                color: Colors.accent
                            }
                        }

                        // The current file on its own line — a long name must
                        // not elide the numbers off the line below it.
                        Text {
                            textFormat: Text.PlainText
                            visible: (modelData.detail || "") !== ""
                            width: parent.width
                            text: modelData.detail || ""
                            color: Colors.textDim
                            font.pixelSize: Sizes.text(11)
                            elide: Text.ElideMiddle
                        }

                        // Nautilus's details line: bytes, rate, time.
                        Text {
                            textFormat: Text.PlainText
                            readonly property string line: {
                                const bits = [];
                                if (modelData.transferred) bits.push(modelData.transferred);
                                if (modelData.remaining) bits.push(modelData.remaining);
                                return bits.join(" — ");
                            }
                            visible: line !== ""
                            width: parent.width
                            text: line
                            color: Colors.textDim
                            font.pixelSize: Sizes.text(11)
                            elide: Text.ElideRight
                        }
                    }
                }
            }
        }
    }

    // One menu for every row; the click stamps which row it is about.
    // crow-files: arranged by menus.toml's [menu.sidebar] (CrowMenus); the
    // owner's own commands go to Main through crowCommandRequested.
    Menu {
        id: rowMenu
        objectName: "sidebarRowMenu"

        property string rowLocation: ""
        property string rowSection: ""
        property string crowRowName: "" // crow-files: for Remove Network Drive
        property var crowState: null
        property var crowLabels: ({})
        property var crowContext: ({})

        onAboutToShow: {
            crowContext = {
                folder: rowLocation,
                section: rowSection,
                items: rowLocation !== "" ? [{ path: rowLocation, isDir: true, contentType: "inode/directory" }] : [],
                available: {}
            };
            const context = crowContext;
            CrowMenus.arrange(rowMenu, "sidebar", context, entry => root.crowCommandRequested(entry, context));
        }

        MenuItem {
            objectName: "crow:open-in-new-tab"
            text: CrowMenus.label(rowMenu, "open-in-new-tab", qsTr("Open in New Tab"))
            enabled: rowMenu.rowLocation !== "" && rowMenu.rowLocation !== "network:///"
            onTriggered: root.openInNewTabRequested(rowMenu.rowLocation)
        }

        MenuItem {
            objectName: "crow:reorder-bookmarks"
            text: CrowMenus.label(rowMenu, "reorder-bookmarks", qsTr("Reorder Bookmarks"))
            visible: rowMenu.rowSection === "Bookmarks"
            height: visible ? implicitHeight : 0
            onTriggered: root.reorderMode = true
        }

        MenuItem {
            objectName: "crow:remove-bookmark"
            text: CrowMenus.label(rowMenu, "remove-bookmark", qsTr("Remove Bookmark"))
            visible: rowMenu.rowSection === "Bookmarks"
            height: visible ? implicitHeight : 0
            onTriggered: places.removeBookmark(rowMenu.rowLocation)
        }

        // crow-files: permanent network drives (phase 8)
        MenuItem {
            readonly property QtObject drives: Platform.crowControl ? Platform.crowControl.networkDrives : null
            text: qsTr("Add Network Drive…")
            visible: rowMenu.rowLocation === "network:///" && drives !== null && drives.available && !root.picker
            height: visible ? implicitHeight : 0
            onTriggered: drives.requestAdd()
        }
        MenuItem {
            readonly property QtObject drives: Platform.crowControl ? Platform.crowControl.networkDrives : null
            readonly property string driveId: drives && rowMenu.rowLocation !== "" ? drives.driveAt(rowMenu.rowLocation) : ""
            objectName: "crowEditNetworkDrive"
            text: qsTr("Change Network Drive…")
            visible: driveId !== "" && !root.picker
            height: visible ? implicitHeight : 0
            onTriggered: root.crowEditNetworkDriveRequested(driveId)
        }
        MenuItem {
            readonly property QtObject drives: Platform.crowControl ? Platform.crowControl.networkDrives : null
            readonly property string driveId: drives && rowMenu.rowLocation !== "" ? drives.driveAt(rowMenu.rowLocation) : ""
            objectName: "crowRemoveNetworkDrive"
            text: qsTr("Remove Network Drive…")
            visible: driveId !== "" && !root.picker
            height: visible ? implicitHeight : 0
            onTriggered: root.crowRemoveNetworkDriveRequested(driveId, rowMenu.crowRowName)
        }

        MenuItem {
            objectName: "crow:empty-trash"
            text: CrowMenus.label(rowMenu, "empty-trash", qsTr("Empty Trash…"))
            visible: rowMenu.rowLocation === "trash:///"
            height: visible ? implicitHeight : 0
            onTriggered: root.emptyTrashRequested()
        }
    }

    // The hairline that separates the sidebar from the view.
    Rectangle {
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: Sizes.px(1)
        color: Colors.border
    }
}
