import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Omanta.Runtime

// A window. Several tabs, one visible at a time, plus the chrome that acts on
// whichever is current. Windows are independent — closing one never disturbs
// another, and the process exits with the last.
ApplicationWindow { // crow-files: was Window; passes the zoomed font to every control and dialog
    id: root

    property string initialPath: Platform.homePath()
    property string initialSelection: ""

    // A tab slot holds one pane, or two while split view (F3) is on. The
    // chrome acts on the slot's active pane, so `currentTab` stays the one
    // name everything below routes through.
    readonly property Item currentSlot: tabsRepeater.count > 0
                                        ? tabsRepeater.itemAt(stack.currentIndex) : null
    readonly property Item currentTab: currentSlot ? currentSlot.activePane : null
    readonly property bool splitOpen: currentSlot ? currentSlot.split : false
    readonly property int activePane: currentSlot ? currentSlot.activePaneIndex : 0

    // Read from C++ so a second launch can raise this window rather than
    // opening a duplicate of somewhere already on screen. The rest is the
    // window's observable state, which is what lets the UI be tested by
    // driving real keystrokes instead of trusting a screenshot.
    readonly property string currentPath: currentTab ? currentTab.path : ""
    readonly property int selectionCount: currentTab ? currentTab.selectionCount : 0
    readonly property string currentName: currentTab && currentTab.currentIndex >= 0
                                          ? currentTab.files.valueAt(currentTab.currentIndex, "name") : ""
    readonly property string viewMode: currentTab ? currentTab.viewMode : ""
    readonly property bool showHidden: currentTab ? currentTab.showHidden : false
    readonly property int sortKey: currentTab ? currentTab.sortKey : 0
    readonly property bool sortDescending: currentTab ? currentTab.sortDescending : false
    readonly property int zoom: currentTab ? currentTab.zoom : 0
    readonly property int visibleCount: currentTab ? currentTab.files.count : 0
    // The drop hint and the sidebar's New Bookmark row, readable over D-Bus
    // so a real compositor drag can be verified from a script.
    readonly property string dragHint: DragDrop.text
    readonly property bool dragHintShown: dropHint.visible
    readonly property bool bookmarkDropTarget: sidebar.bookmarkDropTarget
    // The proxy's live value, not the Settings one: reading it end-to-end
    // proves the file → Settings → binding → proxy chain, which is what the
    // UI verification asserts on.
    readonly property bool foldersFirst: currentTab ? currentTab.files.foldersFirst : false
    // Same idea for list columns: the view's rendered set, joined for D-Bus.
    readonly property string listColumns: currentTab && currentTab.listColumns
                                          ? currentTab.listColumns.join(",") : ""
    readonly property string iconCaptions: currentTab && currentTab.iconCaptions
                                           ? currentTab.iconCaptions.join(",") : ""
    // The rendered Size cell of the current row — "12 items" for folders.
    readonly property string currentSizeCell: currentTab
                                              ? currentTab.currentSizeCell : ""
    // The current row's tree state — how verify-ui asserts expandable folders.
    readonly property int currentDepth: currentTab ? currentTab.currentDepth : 0
    readonly property bool currentExpanded: currentTab ? currentTab.currentExpanded : false
    // Live + queued operations, for the popover button and verify-ui.
    readonly property int operationsCount: FileOperations.operations.length
    readonly property int tabCount: tabModel.count

    // The sidebar (GitHub #5). Wide, it sits beside the files and F9 flips
    // the saved Settings.showSidebar. Narrow — half a laptop screen when
    // tiled — it hides itself, like Nautilus, and F9 or the header button
    // slides it over the files instead; picking a place slides it away.
    readonly property bool sidebarNarrow: width < 720
    property bool sidebarOverlayOpen: false
    readonly property bool sidebarInline: !sidebarNarrow && Settings.showSidebar
    readonly property bool sidebarVisible: sidebarNarrow ? sidebarOverlayOpen : Settings.showSidebar
    onSidebarNarrowChanged: sidebarOverlayOpen = false

    function toggleSidebar() {
        if (sidebarNarrow)
            sidebarOverlayOpen = !sidebarOverlayOpen;
        else
            Settings.showSidebar = !Settings.showSidebar;
    }
    readonly property int placesCount: sidebar.placesCount

    // Search: Ctrl+F opens the bar, Escape closes it. Published for the UI
    // verification script like everything else it drives.
    property bool searchOpen: false
    readonly property string searchQuery: currentTab ? currentTab.searchQuery : ""
    readonly property bool searchContent: currentTab ? currentTab.searchContent : false
    // The filter popover's state, for WindowState.
    readonly property string searchDateRange: currentTab ? currentTab.searchDateRange : "any"
    readonly property string searchDateKind: currentTab ? currentTab.searchDateKind : "modified"
    readonly property string searchTypeFilter: currentTab ? currentTab.searchTypeFilter : "any"
    // The index only answers for local folders — elsewhere the toggle hides.
    readonly property bool searchContentAvailable: currentTab
        ? Platform.isLocal(currentTab.path) : false

    function openSearch() {
        searchOpen = true;
        searchField.forceActiveFocus();
        searchField.selectAll();
    }

    function toggleSearchContent() {
        if (!currentTab || !searchContentAvailable)
            return;
        if (!searchOpen)
            openSearch();
        currentTab.searchContent = !currentTab.searchContent;
    }

    // crow-files: a saved search from the sidebar (sidebar.toml): open its
    // folder, then search it with the filters set; "*" is any name.
    function crowOpenSearch(search) {
        if (!currentTab)
            return;
        currentTab.navigate(search.folder);
        if (currentTab.path !== search.folder) {
            flash(qsTr("Can't open “%1”").arg(search.folder));
            return;
        }
        currentTab.searchContent = false;
        currentTab.searchDateKind = "modified";
        currentTab.searchDateRange = search.changed || "any";
        currentTab.searchTypeFilter = search.type || "any";
        currentTab.crowSearchRecursion = search.subfolders === false ? "never" : "always";
        currentTab.searchQuery = search.text || "*";
        openSearch(); // the keyboard in the field, as Ctrl+F: Escape closes
    }

    function closeSearch() {
        searchOpen = false;
        if (currentTab)
            currentTab.searchQuery = "";
        returnFocusToView();
    }

    // The properties dialog's own state, published for the same reason: it is
    // the only way to assert on a dialog without a human looking at it.
    readonly property bool preferencesOpen: preferencesDialog.opened
    readonly property bool propertiesOpen: propertiesDialog.opened
    readonly property string propertiesName: propertiesDialog.subjectName
    readonly property int propertiesCount: propertiesDialog.subjectCount
    // A string, not a number: a byte count travels over D-Bus as a double and
    // comes back out as "4321.0", which is a needlessly awkward thing to assert
    // on — and a lossy one once a file is bigger than 2^53.
    readonly property string propertiesSize: String(propertiesDialog.subjectSize)
    readonly property string propertiesMode: propertiesDialog.subjectMode
    readonly property int propertiesTab: propertiesDialog.currentTab

    width: 1100
    height: 720
    minimumWidth: 640
    minimumHeight: 400
    visible: true
    // Transparent, not Colors.window: each region (toolbar, tab strip,
    // sidebar, content pane, server bar) paints its surface exactly once —
    // a translucent base under translucent chrome would stack the
    // backgroundOpacity alpha twice in the chrome areas.
    color: "transparent"
    font.family: Qt.application.font.family // crow-files: size tokens
    font.pixelSize: Sizes.body // crow-files: size tokens
    title: currentTab ? currentTab.title + " — Crow Files" : "Crow Files" // crow-files: fork name

    // Quick Controls (menus, dialogs, fields, scrollbars) paint from the
    // palette. Without this they wear the style's stock grey and look like
    // a foreign toolkit dropped into an Omarchy window.
    //
    // The text roles are set per group, never bare: a bare role writes all
    // three groups, so every theme change (Colors re-binding) overwrote
    // disabled.* and disabled menu entries drew at full strength.
    palette {
        window: Colors.chrome
        base: Colors.window
        alternateBase: Colors.chrome
        button: Colors.chrome
        active.text: Colors.text
        active.windowText: Colors.text
        active.buttonText: Colors.text
        inactive.text: Colors.text
        inactive.windowText: Colors.text
        inactive.buttonText: Colors.text
        highlight: Colors.selection
        highlightedText: Colors.selectionText
        mid: Colors.border
        midlight: Colors.hover
        dark: Colors.border
        light: Colors.hover
        placeholderText: Colors.textDim
        toolTipBase: Colors.chrome
        toolTipText: Colors.text
        disabled {
            text: Colors.textDim
            buttonText: Colors.textDim
            windowText: Colors.textDim
        }
    }

    onClosing: App.windowClosed(root)

    // ---- tabs -------------------------------------------------------------

    // tabPath and tabSelection are where a tab opened; tabTitle follows it as
    // it navigates, for the strip.
    ListModel { id: tabModel }

    function addTab(path, selection) {
        tabModel.append({ tabPath: path, tabSelection: selection || "", tabTitle: "" });
        stack.currentIndex = tabModel.count - 1;
    }

    function closeTab(index) {
        if (tabModel.count <= 1) {
            root.close();
            return;
        }
        tabModel.remove(index);
        stack.currentIndex = Math.min(index, tabModel.count - 1);
    }

    function cycleTab(delta) {
        if (tabModel.count < 2)
            return;
        stack.currentIndex = (stack.currentIndex + delta + tabModel.count) % tabModel.count;
    }

    Component.onCompleted: {
        addTab(root.initialPath, root.initialSelection);
        if (currentTab)
            currentTab.forceActiveFocus();
        // First launch on Omarchy puts the switch in the Toggle menu, once.
        DefaultFileManager.offerToggleMenu(Settings);
    }

    // ---- chrome -----------------------------------------------------------

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: Sizes.px(44)
            color: Colors.chrome

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Sizes.px(8)
                anchors.rightMargin: Sizes.px(8)
                spacing: Sizes.px(4)

                // Nautilus 50's sidebar header: search, the app name and
                // the main menu sit over the sidebar column; with the sidebar
                // hidden (F9) the two buttons stay, compact, and the name goes.
                RowLayout {
                    spacing: Sizes.px(4)
                    // A nested layout defaults to fillWidth: true — it would
                    // fight the path bar for every spare pixel.
                    Layout.fillWidth: false
                    Layout.preferredWidth: root.sidebarInline ? sidebar.width - Sizes.px(16) : -1
                    Layout.rightMargin: root.sidebarInline ? Sizes.px(8) : 0

                    // Nautilus 50's show-sidebar button: only while the
                    // sidebar is out of the layout, hidden or narrow.
                    ToolbarButton {
                        visible: !root.sidebarInline
                        glyph: "view-sidebar"
                        tip: qsTr("Show Sidebar (F9)")
                        active: root.sidebarOverlayOpen
                        onTriggered: root.toggleSidebar()
                    }

                    ToolbarButton {
                        symbol: "⌕"
                        tip: "Search (Ctrl+F)"
                        active: root.searchOpen
                        onTriggered: root.searchOpen ? root.closeSearch() : root.openSearch()
                    }

                    // Issue #28: New Folder one click away, not only in the
                    // ⋮ and right-click menus.
                    ToolbarButton {
                        id: newFolderButton
                        objectName: "newFolderButton"
                        symbol: "+"
                        tip: qsTr("New Folder (Ctrl+Shift+N)")
                        enabled: root.currentTab !== null && root.viewWritable
                        onTriggered: root.newFolder()
                    }

                    Text {
                        id: appTitle
                        textFormat: Text.PlainText
                        visible: root.sidebarInline
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        // Search and + sit to the left, only the menu to the
                        // right: pad by one button so the name stays centred.
                        // crow-files: only as much as fits, so the longer name
                        // never spills over the + button.
                        rightPadding: Math.max(0, Math.min(newFolderButton.width + Sizes.px(4),
                                                           width - appTitleMetrics.advanceWidth))
                        TextMetrics { id: appTitleMetrics; font: appTitle.font; text: appTitle.text }
                        text: "Crow Files" // crow-files: fork name
                        // crow-files: a narrow (resized) sidebar leaves no room for the
                        // name: hide it rather than draw it over the buttons.
                        clip: true
                        opacity: appTitleMetrics.advanceWidth <= width ? 1 : 0
                        color: Colors.text
                        font.pixelSize: Sizes.text(14)
                        font.bold: true
                    }

                    ToolbarButton {
                        id: menuButton
                        symbol: "≡"
                        tip: "Main menu"
                        onTriggered: mainMenu.popup(menuButton, 0, menuButton.height)
                    }
                }

                ToolbarButton {
                    symbol: "←"
                    tip: "Back (Alt+Left)"
                    enabled: root.currentTab && root.currentTab.history.canGoBack
                    onTriggered: root.currentTab.goBack()
                }

                ToolbarButton {
                    symbol: "→"
                    tip: "Forward (Alt+Right)"
                    enabled: root.currentTab && root.currentTab.history.canGoForward
                    onTriggered: root.currentTab.goForward()
                }

                PathBar {
                    id: pathBar
                    objectName: "pathBar"

                    Layout.fillWidth: true
                    Layout.preferredHeight: Sizes.px(32)
                    visible: !root.searchOpen
                    path: root.currentTab ? root.currentTab.path : ""
                    onMenuRequested: pathBarMenu.popup()
                    onNavigateRequested: target => {
                        if (root.currentTab)
                            root.currentTab.navigate(target);
                        // Same rule as the dialogs: whoever took the keyboard
                        // gives it back. Without this, the first arrow key
                        // after a committed Ctrl+L lands in the path bar.
                        root.returnFocusToView();
                    }
                }

                // Search lives in the path bar's slot, as in Nautilus: no
                // extra row — the field replaces the breadcrumbs in place
                // while search is open, and the query still lives on the
                // tab so switching tabs shows that tab's search.
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: Sizes.px(32)
                    visible: root.searchOpen
                    radius: Colors.radius
                    color: Colors.window
                    border.color: searchField.activeFocus ? Colors.accent : Colors.border
                    border.width: Sizes.line

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: Sizes.px(10)
                        anchors.rightMargin: Sizes.px(6)
                        spacing: Sizes.px(6)

                        Text {
                            textFormat: Text.PlainText
                            text: "⌕"
                            color: Colors.textDim
                            font.pixelSize: Sizes.text(15)
                        }

                        TextField {
                            id: searchField

                            Layout.fillWidth: true
                            color: Colors.text
                            font.pixelSize: Sizes.text(13)
                            background: null
                            placeholderText: qsTr("Search current folder")
                            selectByMouse: true
                            onTextEdited: {
                                if (root.currentTab)
                                    root.currentTab.searchQuery = text;
                            }
                            Keys.onEscapePressed: root.closeSearch()
                            Keys.onDownPressed: {
                                // Hand the keyboard to the results without closing.
                                root.returnFocusToView();
                                if (root.currentTab && root.currentTab.files.count > 0)
                                    root.currentTab.setCurrent(0, false);
                            }
                        }

                        Text {
                            textFormat: Text.PlainText
                            visible: root.currentTab && root.currentTab.searching
                            text: qsTr("searching…")
                            color: Colors.accent
                            font.pixelSize: Sizes.text(11)
                        }

                        // File-name vs full-text, Nautilus's search filter
                        // at the field's right edge. Hidden where the index
                        // can't answer (non-local).
                        Rectangle {
                            visible: root.searchContentAvailable
                            implicitWidth: contentsLabel.implicitWidth + Sizes.px(16)
                            implicitHeight: Sizes.px(22)
                            radius: Sizes.px(4)
                            color: root.searchContent ? Colors.selection
                                 : contentsMouse.containsMouse ? Colors.hover : "transparent"
                            border.color: root.searchContent ? Colors.selection : Colors.border
                            border.width: Sizes.line

                            Text {
                                textFormat: Text.PlainText
                                id: contentsLabel
                                anchors.centerIn: parent
                                text: qsTr("Contents")
                                color: root.searchContent ? Colors.selectionText : Colors.textDim
                                font.pixelSize: Sizes.text(11)
                            }

                            MouseArea {
                                id: contentsMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: root.toggleSearchContent()
                            }

                            ToolTip.visible: contentsMouse.containsMouse
                            ToolTip.text: qsTr("Search file contents (Ctrl+Shift+F)")
                            ToolTip.delay: 600
                        }

                        // Nautilus's search filters: a date window and a file
                        // type, in a popover off the field's edge. The chip
                        // stays lit while any filter narrows the results.
                        Rectangle {
                            readonly property bool filtersActive: root.currentTab
                                && (root.currentTab.searchDateRange !== "any"
                                    || root.currentTab.searchTypeFilter !== "any")

                            implicitWidth: filtersLabel.implicitWidth + Sizes.px(16)
                            implicitHeight: Sizes.px(22)
                            radius: Sizes.px(4)
                            color: filtersActive ? Colors.selection
                                 : filtersMouse.containsMouse ? Colors.hover : "transparent"
                            border.color: filtersActive ? Colors.selection : Colors.border
                            border.width: Sizes.line

                            Text {
                                textFormat: Text.PlainText
                                id: filtersLabel
                                anchors.centerIn: parent
                                text: qsTr("Filters")
                                color: parent.filtersActive ? Colors.selectionText : Colors.textDim
                                font.pixelSize: Sizes.text(11)
                            }

                            MouseArea {
                                id: filtersMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: filterPopover.visible ? filterPopover.close()
                                                                 : filterPopover.open()
                            }

                            ToolTip.visible: filtersMouse.containsMouse && !filterPopover.visible
                            ToolTip.text: qsTr("Filter by date and file type")
                            ToolTip.delay: 600

                            Popup {
                                id: filterPopover

                                y: parent.height + Sizes.px(10)
                                x: parent.width - width
                                width: Sizes.px(330)
                                padding: Sizes.px(14)
                                background: Rectangle {
                                    color: Colors.chrome
                                    border.color: Colors.border
                                    border.width: Sizes.line
                                    radius: Colors.radius
                                }

                                // Sampled, not bound: interacting with a
                                // ComboBox writes currentIndex, which would
                                // sever a binding on first use (sixth
                                // appearance of this pattern).
                                onAboutToShow: {
                                    const tab = root.currentTab;
                                    rangeCombo.currentIndex =
                                        Math.max(0, rangeValues.indexOf(tab.searchDateRange));
                                    kindCombo.currentIndex =
                                        Math.max(0, kindValues.indexOf(tab.searchDateKind));
                                    typeCombo.currentIndex =
                                        Math.max(0, typeValues.indexOf(tab.searchTypeFilter));
                                }

                                readonly property var rangeValues:
                                    ["any", "today", "yesterday", "week", "month", "year"]
                                readonly property var rangeLabels:
                                    [qsTr("Any time"), qsTr("Today"), qsTr("Since yesterday"),
                                     qsTr("Last 7 days"), qsTr("Last 30 days"), qsTr("Last year")]
                                readonly property var kindValues:
                                    ["modified", "created", "accessed"]
                                readonly property var kindLabels:
                                    [qsTr("Last Modified"), qsTr("Created"), qsTr("Last Used")]
                                readonly property var typeValues:
                                    ["any", "folders", "documents", "illustration", "music",
                                     "pdf", "pictures", "presentations", "spreadsheets",
                                     "text", "videos"]
                                readonly property var typeLabels:
                                    [qsTr("Anything"), qsTr("Folders"), qsTr("Documents"),
                                     qsTr("Illustration"), qsTr("Music"), qsTr("PDF / PostScript"),
                                     qsTr("Pictures"), qsTr("Presentations"), qsTr("Spreadsheets"),
                                     qsTr("Text Files"), qsTr("Videos")]

                                contentItem: Column {
                                    spacing: Sizes.px(10)

                                    Text {
                                        textFormat: Text.PlainText
                                        text: qsTr("When")
                                        color: Colors.text
                                        font.pixelSize: Sizes.text(12)
                                        font.bold: true
                                    }

                                    Row {
                                        spacing: Sizes.px(8)

                                        ComboBox {
                                            id: rangeCombo
                                            width: Sizes.px(150)
                                            model: filterPopover.rangeLabels
                                            onActivated: root.currentTab.searchDateRange =
                                                filterPopover.rangeValues[currentIndex]
                                        }

                                        ComboBox {
                                            id: kindCombo
                                            width: Sizes.px(132)
                                            enabled: rangeCombo.currentIndex > 0
                                            model: filterPopover.kindLabels
                                            onActivated: root.currentTab.searchDateKind =
                                                filterPopover.kindValues[currentIndex]
                                        }
                                    }

                                    Text {
                                        textFormat: Text.PlainText
                                        text: qsTr("What")
                                        color: Colors.text
                                        font.pixelSize: Sizes.text(12)
                                        font.bold: true
                                    }

                                    ComboBox {
                                        id: typeCombo
                                        width: Sizes.px(290)
                                        model: filterPopover.typeLabels
                                        onActivated: root.currentTab.searchTypeFilter =
                                            filterPopover.typeValues[currentIndex]
                                    }
                                }
                            }
                        }

                        // crow-files: a visible way to close the search (Escape
                        // only works while the field has the keyboard).
                        Text {
                            objectName: "crowCloseSearch"
                            textFormat: Text.PlainText
                            text: "✕"
                            color: closeSearchMouse.containsMouse ? Colors.text : Colors.textDim
                            font.pixelSize: Sizes.text(13)

                            MouseArea {
                                id: closeSearchMouse
                                anchors.fill: parent
                                anchors.margins: Sizes.px(-6)
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: root.closeSearch()
                            }

                            ToolTip.visible: closeSearchMouse.containsMouse
                            ToolTip.text: qsTr("Close search (Escape)")
                            ToolTip.delay: 600
                        }
                    }
                }

                ToolbarButton {
                    // Shows the view you'd switch TO: four squares for grid,
                    // lines for list. "▦" was a crosshatch mess at 15px.
                    glyph: root.currentTab && root.currentTab.viewMode === "list" ? "view-grid" : ""
                    symbol: "☰"
                    tip: "Switch view (Ctrl+1 / Ctrl+2)"
                    onTriggered: {
                        if (root.currentTab)
                            root.setViewMode(root.currentTab.viewMode === "list" ? "icon" : "list");
                    }
                }

                ToolbarButton {
                    id: viewOptionsButton
                    symbol: "▼"
                    symbolSize: Sizes.px(12)
                    tip: "View options"
                    onTriggered: viewOptionsMenu.popup(viewOptionsButton, 0, viewOptionsButton.height)
                }

                ToolbarButton {
                    symbol: "✕"
                    symbolSize: Sizes.px(13)
                    tip: "Close window (Ctrl+Shift+W)"
                    onTriggered: root.close()
                }
            }
        }

        // Tab strip, hidden when there is only one tab — same as Nautilus.
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: visible ? Sizes.px(32) : 0
            visible: tabModel.count > 1
            color: Colors.chrome

            Row {
                anchors.fill: parent
                anchors.leftMargin: Sizes.px(6)
                spacing: Sizes.px(2)

                Repeater {
                    model: tabModel

                    delegate: Rectangle {
                        required property int index
                        required property string tabPath
                        required property string tabTitle

                        width: Math.min(200, Math.max(120, root.width / tabModel.count - 8))
                        height: Sizes.px(28)
                        anchors.verticalCenter: parent.verticalCenter
                        radius: Sizes.px(4)
                        color: index === stack.currentIndex ? Colors.window
                             : tabMouse.containsMouse ? Colors.hover : "transparent"

                        Text {
                            textFormat: Text.PlainText
                            anchors.left: parent.left
                            anchors.leftMargin: Sizes.px(10)
                            anchors.right: closeButton.left
                            anchors.verticalCenter: parent.verticalCenter
                            text: tabTitle || Platform.baseName(tabPath) || "/"
                            color: index === stack.currentIndex ? Colors.text : Colors.textDim
                            font.pixelSize: Sizes.text(12)
                            elide: Text.ElideRight
                        }

                        Text {
                            textFormat: Text.PlainText
                            id: closeButton
                            // Above tabMouse, which fills the tab and is
                            // declared later — otherwise it takes the click
                            // and the x only switches to its tab.
                            z: 1

                            anchors.right: parent.right
                            anchors.rightMargin: Sizes.px(8)
                            anchors.verticalCenter: parent.verticalCenter
                            text: "×"
                            color: closeMouse.containsMouse ? Colors.text : Colors.textDim
                            font.pixelSize: Sizes.text(14)

                            MouseArea {
                                id: closeMouse
                                anchors.fill: parent
                                anchors.margins: Sizes.px(-4)
                                hoverEnabled: true
                                onClicked: root.closeTab(index)
                            }
                        }

                        MouseArea {
                            id: tabMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            acceptedButtons: Qt.LeftButton | Qt.MiddleButton | Qt.RightButton // crow-files: tab menu
                            onClicked: mouse => {
                                if (mouse.button === Qt.MiddleButton)
                                    root.closeTab(index);
                                else if (mouse.button === Qt.RightButton)
                                    tabMenu.openFor(index);
                                else
                                    stack.currentIndex = index;
                            }
                        }
                    }
                }
            }
        }

        // (The search field lives inline in the toolbar, in the path bar's
        // slot — see above. No separate search row, as in Nautilus.)

        // Sidebar and files. Not a RowLayout: in a narrow window the sidebar
        // slides over the files rather than squeezing them.
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true

            // Dims the files under the slid-over sidebar; a press on it
            // dismisses the sidebar, like clicking outside a dialog.
            Rectangle {
                anchors.fill: parent
                z: 1
                color: "black"
                opacity: root.sidebarOverlayOpen ? 0.3 : 0
                visible: opacity > 0
                Behavior on opacity { NumberAnimation { duration: 150 } }

                MouseArea {
                    anchors.fill: parent
                    enabled: root.sidebarOverlayOpen
                    onPressed: root.sidebarOverlayOpen = false
                }
            }

            Sidebar {
                id: sidebar

                anchors.top: parent.top
                anchors.bottom: parent.bottom
                // crow-files: the width dragged by its edge (SidebarResizer), never most of the window
                width: Math.min(Sizes.sidebarWidth, Math.max(Sizes.px(120), parent.width * 0.6))
                x: root.sidebarVisible ? 0 : -width
                z: 2
                visible: root.sidebarVisible || x > -width
                // Slides only as an overlay; the wide F9 toggle stays instant.
                Behavior on x {
                    enabled: root.sidebarNarrow
                    NumberAnimation { duration: 150; easing.type: Easing.OutCubic }
                }
                currentLocation: root.currentPath
                mounter: windowMounter
                onNavigateRequested: location => {
                    if (root.currentTab)
                        root.currentTab.navigate(location);
                    root.sidebarOverlayOpen = false;
                }
                onMountError: (name, message) => root.flash(qsTr("Could not mount “%1”: %2").arg(name).arg(message))
                onOpsPopoverClosed: root.returnFocusToView()
                onDropRequested: (urls, location) => {
                    if (location === "trash:///")
                        FileOperations.trash(Platform.locationsFromUrls(urls), root);
                    else if (location === "starred:///")
                        StarredStore.star(Platform.locationsFromUrls(urls));
                    else if (root.currentTab)
                        root.currentTab.requestDrop(urls, location);
                }
                onOpenInNewTabRequested: location => {
                    root.addTab(location);
                    root.sidebarOverlayOpen = false;
                }
                onEmptyTrashRequested: emptyTrashConfirm.open()
                onCrowEditNetworkDriveRequested: id => networkDriveDialog.askEdit(id) // crow-files: phase 8
                onCrowRemoveNetworkDriveRequested: (id, name) => { // crow-files: phase 8
                    removeDriveConfirm.driveId = id;
                    removeDriveConfirm.message = qsTr("Remove the network drive “%1”?").arg(name);
                    removeDriveConfirm.open();
                }
                onCrowCommandRequested: (entry, context) => root.crowRunCommand(entry, context) // crow-files
                onCrowSearchRequested: search => { // crow-files
                    root.crowOpenSearch(search);
                    root.sidebarOverlayOpen = false;
                }
            }

            // crow-files: drag the sidebar's edge to resize it.
            SidebarResizer {
                sidebar: sidebar
                active: root.sidebarInline
            }

            Item {
                anchors.fill: parent
                anchors.leftMargin: root.sidebarInline ? sidebar.width : 0

                // The file views' backdrop — the window tone that used to be
                // the root window colour before the root went transparent.
                Rectangle {
                    anchors.fill: parent
                    color: Colors.window
                }

                StackLayout {
                    id: stack

                    anchors.fill: parent
                    currentIndex: 0

                    onCurrentIndexChanged: {
                        if (root.currentTab)
                            root.currentTab.forceActiveFocus();
                    }

                    Repeater {
                        id: tabsRepeater
                        model: tabModel

                        delegate: TabPanes {
                            required property int index
                            required property string tabPath
                            required property string tabSelection

                            // The strip names the tab after its active pane,
                            // as the window title does, not where it opened.
                            readonly property string paneTitle: activePane ? activePane.title : ""
                            onPaneTitleChanged: tabModel.setProperty(index, "tabTitle", paneTitle)
                            Component.onCompleted: tabModel.setProperty(index, "tabTitle", paneTitle)

                            initialPath: tabPath
                            initialSelection: tabSelection
                            onContextMenuRequested: contextMenu.popup()
                            onMountNeeded: location => windowMounter.mountLocation(location)
                            onTransferRequested: (sources, destination, isMove) =>
                                root.startTransfer(sources, destination, isMove, false)
                            onPreviewUnavailable: root.flash(qsTr("Space previews need Sushi — install the sushi package"))
                        }
                    }
                }
            }
        }

        // The server bar — Nautilus's "connect to server" surface, shown only
        // in the Network view. Connecting mounts first (credentials and all),
        // records the address as a known connection, then navigates into it.
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: visible ? Sizes.px(44) : 0
            visible: root.viewingNetwork
            color: Colors.chrome

            Rectangle {
                width: parent.width
                height: Sizes.px(1)
                color: Colors.border
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Sizes.px(12)
                anchors.rightMargin: Sizes.px(12)
                spacing: Sizes.px(8)

                TextField {
                    id: serverField

                    Layout.fillWidth: true
                    Layout.maximumWidth: Sizes.px(420)
                    Layout.preferredHeight: Sizes.px(30)
                    color: Colors.text
                    font.pixelSize: Sizes.text(13)
                    placeholderText: qsTr("Server address")
                    selectByMouse: true
                    onAccepted: root.connectToServer()
                }

                Button {
                    text: qsTr("Connect")
                    enabled: serverField.text.trim() !== ""
                    onClicked: root.connectToServer()
                }

                ToolbarButton {
                    id: protocolsButton

                    symbol: "ⓘ"
                    tip: "Available protocols"
                    onTriggered: protocolsPopover.opened ? protocolsPopover.close()
                                                        : protocolsPopover.open()

                    // Nautilus's Server Addresses help, honest by
                    // construction: only protocols gvfs here can actually
                    // mount are listed.
                    Popup {
                        id: protocolsPopover

                        x: parent.width - width
                        y: -height - Sizes.px(6)
                        padding: Sizes.px(16)

                        contentItem: Column {
                            spacing: Sizes.px(10)

                            Text {
                                textFormat: Text.PlainText
                                anchors.horizontalCenter: parent.horizontalCenter
                                text: qsTr("Server Addresses")
                                color: Colors.text
                                font.pixelSize: Sizes.text(14)
                                font.bold: true
                            }

                            Text {
                                textFormat: Text.PlainText
                                width: Sizes.px(320)
                                text: qsTr("Server addresses are made up of a protocol prefix and an address. Examples:")
                                color: Colors.textDim
                                font.pixelSize: Sizes.text(12)
                                wrapMode: Text.WordWrap
                            }

                            Text {
                                textFormat: Text.PlainText
                                width: Sizes.px(320)
                                text: "smb://gnome.org, ssh://192.168.0.1, ftp://[2001:db8::1]"
                                color: Colors.text
                                font.pixelSize: Sizes.text(12)
                                wrapMode: Text.WrapAnywhere
                            }

                            GridLayout {
                                columns: 2
                                columnSpacing: Sizes.px(24)
                                rowSpacing: Sizes.px(4)

                                Text {
                                    textFormat: Text.PlainText
                                    text: qsTr("Available Protocols")
                                    color: Colors.text
                                    font.pixelSize: Sizes.text(12)
                                    font.bold: true
                                }
                                Text {
                                    textFormat: Text.PlainText
                                    text: qsTr("Prefix")
                                    color: Colors.text
                                    font.pixelSize: Sizes.text(12)
                                    font.bold: true
                                }

                                Repeater {
                                    model: root.protocolCells
                                    delegate: Text {
                                        required property var modelData
                                        textFormat: Text.PlainText
                                        text: modelData.text
                                        color: modelData.dim ? Colors.textDim : Colors.text
                                        font.pixelSize: Sizes.text(12)
                                    }
                                }
                            }
                        }
                    }
                }

                Item { Layout.fillWidth: true }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: Sizes.px(24)
            color: Colors.chrome

            Rectangle {
                width: parent.width
                height: Sizes.px(1)
                color: Colors.border
            }

            Text {
                textFormat: Text.PlainText
                anchors.left: parent.left
                anchors.leftMargin: Sizes.px(12)
                anchors.right: parent.right
                anchors.rightMargin: Sizes.px(12)
                anchors.verticalCenter: parent.verticalCenter
                // A long selected name gives up its middle, keeping the start
                // and the extension (and the "(copy)" before it).
                elide: Text.ElideMiddle
                // While something is running, the status line belongs to it.
                text: FileOperations.busy ? FileOperations.statusText
                    : FileOperations.lastError !== "" ? FileOperations.lastError
                    : root.flashText !== "" ? root.flashText
                    : root.currentTab ? root.currentTab.statusText : ""
                color: !FileOperations.busy
                       && (FileOperations.lastError !== "" || root.flashText !== "")
                       ? Colors.error : Colors.textDim
                font.pixelSize: Sizes.text(11)
            }

            Row {
                anchors.right: parent.right
                anchors.rightMargin: Sizes.px(12)
                anchors.verticalCenter: parent.verticalCenter
                spacing: Sizes.px(10)
                visible: FileOperations.busy

                ProgressBar {
                    width: Sizes.px(160)
                    anchors.verticalCenter: parent.verticalCenter
                    from: 0
                    to: 1
                    value: FileOperations.progress
                    indeterminate: FileOperations.progress <= 0
                }

                Text {
                    textFormat: Text.PlainText
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("Cancel")
                    color: cancelMouse.containsMouse ? Colors.text : Colors.accent
                    font.pixelSize: Sizes.text(11)

                    MouseArea {
                        id: cancelMouse
                        anchors.fill: parent
                        anchors.margins: Sizes.px(-6)
                        hoverEnabled: true
                        onClicked: FileOperations.cancel()
                    }
                }
            }

            // An error that nobody dismissed should not sit there forever.
            Timer {
                running: FileOperations.lastError !== "" && !FileOperations.busy
                interval: 8000
                onTriggered: FileOperations.clearError()
            }
        }
    }

    // The tab is the owner of the query; the field follows it — when tabs
    // switch, and when navigation clears the search.
    onSearchQueryChanged: {
        if (searchField.text !== searchQuery)
            searchField.text = searchQuery;
        if (searchQuery === "" && searchOpen && !searchField.activeFocus)
            searchOpen = false;
    }

    // A short-lived message on the status line, for events that have no
    // other surface — a failed mount, mainly.
    property string flashText: ""

    function flash(message) {
        flashText = message;
        flashTimer.restart();
    }

    Timer {
        id: flashTimer
        interval: 8000
        onTriggered: root.flashText = ""
    }

    // ---- crow-files: the owner's own menu commands (menus.toml) -----------

    function crowRunCommand(entry, context) {
        // crow-files: an entry that asks for text first (GitHub's Rename…).
        if (entry.ask && context.input === undefined) {
            crowAskPrompt.entry = entry;
            crowAskPrompt.context = context;
            crowAskPrompt.prompt = entry.askPrompt || entry.label;
            crowAskPrompt.initialText = entry.askInitial || "";
            crowAskPrompt.ask();
            return;
        }
        if (entry.confirm) {
            crowCommandConfirm.entry = entry;
            crowCommandConfirm.context = context;
            // crow-files: an entry may bring its own question and button (GitHub's Make Public…).
            crowCommandConfirm.message = entry.confirmMessage
                ? entry.confirmMessage
                : entry.count > 0
                ? qsTr("Run “%1” on %n item(s)?", "", entry.count).arg(entry.label)
                : qsTr("Run “%1”?").arg(entry.label);
            crowCommandConfirm.confirmText = entry.confirmButton || qsTr("Run");
            crowCommandConfirm.open();
            return;
        }
        const problem = Platform.crowMenus.run(entry.key, context);
        if (problem !== "")
            root.flash(problem);
    }

    ConfirmDialog {
        id: crowCommandConfirm
        objectName: "crowCommandConfirm"
        property var entry: null
        property var context: ({})
        confirmText: qsTr("Run")
        onClosed: root.returnFocusToView()
        onConfirmed: {
            const problem = Platform.crowMenus.run(entry.key, context);
            if (problem !== "")
                root.flash(problem);
        }
    }

    // crow-files: the text an asking entry wants; then on as usual (confirm, run).
    PromptDialog {
        id: crowAskPrompt
        objectName: "crowAskPrompt"
        property var entry: null
        property var context: ({})
        onAccepted_: text => {
            const e = Object.assign({}, entry);
            if (e.confirmMessage)
                e.confirmMessage = e.confirmMessage.split("{name}").join(text);
            root.crowRunCommand(e, Object.assign({}, context, { input: text }));
        }
        onRejected: root.returnFocusToView()
    }

    // crow-files: GitHub downloads report in the status line; the line stays
    // while the job runs and fades as usual once it's done.
    Connections {
        target: Platform.crowControl ? Platform.crowControl.github : null
        function onMessage(text) {
            root.flashText = text;
            if (Platform.crowControl.github.busy)
                flashTimer.stop();
            else
                flashTimer.restart();
        }
        function onBusyChanged() {
            if (!Platform.crowControl.github.busy)
                flashTimer.restart();
        }
    }

    Connections {
        target: Platform.crowMenus
        // refresh = true: the folder the command ran in shows its results.
        function onCommandFinished(folder, refresh) {
            if (refresh && root.currentTab && root.currentTab.path === folder)
                root.currentTab.reload();
        }
    }

    // ---- file operations --------------------------------------------------

    function selection() { return currentTab ? currentTab.selectedPaths() : []; }

    // Switching views also persists the choice as the default for new tabs
    // and windows — Nautilus writes default-folder-viewer the same way.
    function setViewMode(mode) {
        if (!currentTab)
            return;
        currentTab.viewMode = mode;
        Settings.defaultViewMode = mode;
    }

    // A modal dialog takes the keyboard; nothing gives it back automatically.
    // Without this, the first New Folder leaves the window unnavigable.
    function returnFocusToView() {
        if (currentTab)
            currentTab.forceActiveFocus();
    }

    function newFolder() {
        if (!viewWritable)
            return;
        newFolderPrompt.initialText = qsTr("New Folder");
        newFolderPrompt.ask();
    }

    function renameSelected() {
        // Recent rows are pointers at files elsewhere; renaming the pointer
        // is meaningless and renaming the target would strand it. Nautilus
        // disables rename here too.
        if (viewingRecent)
            return;
        const paths = selection();
        if (paths.length === 0)
            return;
        if (paths.length === 1) {
            renamePrompt.target = paths[0];
            renamePrompt.initialText = Platform.baseName(paths[0]);
            renamePrompt.ask();
        } else if (currentTab.batchRenamable) {
            batchRenameDialog.askAbout(currentTab.selectedItems(), currentTab.allNames());
        }
    }

    // The virtual roots make no sense as bookmarks; anything with a real
    // location — local or a mounted share — is fair game, as in Nautilus.
    readonly property bool folderBookmarkable: {
        if (!currentTab || currentTab.path === "")
            return false;
        const path = currentTab.path;
        return path !== "trash:///" && path !== "recent:///"
            && path !== "network:///" && path !== "starred:///";
    }

    function toggleBookmark() {
        if (folderBookmarkable)
            sidebar.toggleBookmark(currentTab.path);
    }

    // Rows in the trash cannot be trashed again — there, the delete key means
    // what Nautilus makes it mean: permanent delete, behind the confirm.
    readonly property bool viewingTrash: currentTab ? currentTab.path === "trash:///" : false

    // Recent rows resolve to their target files for every operation (the tab
    // does that in selectedPaths/activate), but the view itself takes no new
    // files and its rows keep their real names — so rename, paste and New
    // Folder are off here, as in Nautilus.
    readonly property bool viewingRecent: currentTab ? currentTab.viewingRecent : false

    // Whether the view is somewhere files can be created: any real directory,
    // not one of the four virtual roots. Gates New Folder and Paste.
    readonly property bool viewWritable: {
        if (!currentTab || currentTab.path === "")
            return false;
        const path = currentTab.path;
        return path !== "trash:///" && path !== "recent:///"
            && path !== "network:///" && path !== "starred:///";
    }

    // The Network view carries its own chrome: the server bar below the view
    // and Forget Connection in the context menu.
    readonly property bool viewingNetwork: currentTab ? currentTab.viewingNetwork : false
    readonly property bool serverBarVisible: viewingNetwork

    // The protocol help's table cells (label, prefix, label, prefix…),
    // filtered to what gvfs on this machine can actually mount.
    readonly property var protocolCells: {
        const schemes = Platform.supportedSchemes();
        const known = [
            { scheme: "afp", label: qsTr("AppleTalk"), prefix: "afp://" },
            { scheme: "ftp", label: qsTr("File Transfer Protocol"),
              prefix: schemes.indexOf("ftps") >= 0 ? "ftp:// or ftps://" : "ftp://" },
            { scheme: "nfs", label: qsTr("Network File System"), prefix: "nfs://" },
            { scheme: "smb", label: qsTr("Samba"), prefix: "smb://" },
            { scheme: "sftp", label: qsTr("SSH File Transfer Protocol"),
              prefix: schemes.indexOf("ssh") >= 0 ? "sftp:// or ssh://" : "sftp://" },
            { scheme: "dav", label: qsTr("WebDAV"),
              prefix: schemes.indexOf("davs") >= 0 ? "dav:// or davs://" : "dav://" },
        ];
        const cells = [];
        for (const p of known) {
            if (schemes.indexOf(p.scheme) < 0)
                continue;
            cells.push({ text: p.label, dim: false });
            cells.push({ text: p.prefix, dim: true });
        }
        return cells;
    }

    // The address being connected to through the server bar. Only a mount
    // this window asked for lands in the known-connections store — a sidebar
    // click on an unmounted volume must not.
    property string pendingServer: ""

    function connectToServer() {
        if (!currentTab)
            return;
        const address = serverField.text.trim();
        if (address === "")
            return;
        if (address.indexOf("://") < 0) {
            flash(qsTr("Addresses need a protocol prefix — smb://, sftp://, ftp://…"));
            return;
        }
        pendingServer = Platform.resolvePath(address, "");
        windowMounter.mountLocation(address);
    }

    function compressSelected() {
        const paths = selection();
        if (paths.length === 0 || !currentTab)
            return;
        // A single item suggests its own name, as Nautilus does.
        const suggested = paths.length === 1
            ? Platform.archiveStem(Platform.baseName(paths[0])) : "";
        compressDialog.askAbout(paths, currentTab.path, suggested, currentTab.allNames());
    }

    function extractSelected() {
        const paths = selection();
        if (paths.length > 0 && currentTab)
            FileOperations.extractHere(paths, currentTab.path);
    }

    // "Extract to…" — same operation, the destination picked first.
    function extractSelectedTo() {
        const paths = selection();
        if (paths.length === 0 || !currentTab)
            return;
        extractPicker.pendingArchives = paths;
        const what = paths.length === 1
            ? "\u201c" + Platform.baseName(paths[0]) + "\u201d"
            : qsTr("%1 archives").arg(paths.length);
        extractPicker.askFor(currentTab.path, qsTr("Extract %1 to:").arg(what));
    }

    // "Move to…" / "Copy to…" — a paste whose destination is picked first,
    // through the same clash check as paste and drops.
    function transferSelectedTo(isMove) {
        const paths = selection();
        if (paths.length === 0 || !currentTab)
            return;
        transferPicker.pendingPaths = paths;
        transferPicker.isMove = isMove;
        const what = paths.length === 1
            ? "\u201c" + Platform.baseName(paths[0]) + "\u201d"
            : qsTr("%1 items").arg(paths.length);
        transferPicker.askFor(currentTab.path,
            (isMove ? qsTr("Move %1 to:") : qsTr("Copy %1 to:")).arg(what));
    }

    function trashSelected() {
        if (viewingTrash) {
            deleteSelected();
            return;
        }
        const paths = selection();
        if (paths.length > 0)
            FileOperations.trash(paths, root);
    }

    function restoreSelected() {
        if (!currentTab)
            return;
        const originals = currentTab.selectedOrigPaths();
        if (originals.length > 0)
            FileOperations.restoreFromTrash(originals);
    }

    function deleteSelected() {
        const paths = selection();
        if (paths.length === 0)
            return;
        deleteConfirm.message = paths.length === 1
            ? qsTr("Permanently delete “%1”?").arg(Platform.baseName(paths[0]))
            : qsTr("Permanently delete %1 items?").arg(paths.length);
        deleteConfirm.detail = qsTr("This cannot be undone.");
        deleteConfirm.pending = paths;
        deleteConfirm.open();
    }

    function paste() {
        if (!currentTab || !viewWritable)
            return;
        // Only a cut is used up by its paste; copied files stay on the
        // clipboard to be pasted again, as in Nautilus.
        const cut = Clipboard.isCut();
        startTransfer(Clipboard.paths(), currentTab.path, cut, cut);
    }

    // One flow for everything that lands files somewhere: paste and drops
    // both check for name clashes up front and share the conflict dialog.
    property var pendingTransfer: null

    function startTransfer(paths, destination, isMove, fromCut) {
        if (paths.length === 0 || !destination)
            return;
        pendingTransfer = { paths: paths, destination: destination,
                            isMove: isMove, fromCut: fromCut === true };
        const clashes = Platform.collisions(paths, destination);
        if (clashes.length > 0)
            conflictDialog.askAbout(clashes);
        else
            performTransfer(FileOperations.RenameNew);
    }

    function performTransfer(policy) {
        const transfer = pendingTransfer;
        pendingTransfer = null;
        if (!transfer)
            return;
        if (transfer.isMove)
            FileOperations.move(transfer.paths, transfer.destination, policy);
        else
            FileOperations.copy(transfer.paths, transfer.destination, policy);
        if (transfer.fromCut)
            Clipboard.clear();
    }

    PromptDialog {
        id: newFolderPrompt
        onClosed: root.returnFocusToView()
        prompt: qsTr("Name for the new folder")
        onAccepted_: name => FileOperations.createFolder(root.currentTab.path, name)
    }

    PromptDialog {
        id: renamePrompt
        onClosed: root.returnFocusToView()
        property string target: ""
        prompt: qsTr("New name")
        selectStem: true
        onAccepted_: name => FileOperations.rename(target, name)
    }

    ConfirmDialog {
        id: deleteConfirm
        onClosed: root.returnFocusToView()
        property var pending: []
        confirmText: qsTr("Delete")
        onConfirmed: FileOperations.deletePermanently(pending)
    }

    ConfirmDialog {
        id: emptyTrashConfirm
        onClosed: root.returnFocusToView()
        message: qsTr("Empty the trash?")
        detail: qsTr("Everything in the trash will be permanently deleted. This cannot be undone.")
        confirmText: qsTr("Empty Trash")
        onConfirmed: FileOperations.emptyTrash()
    }

    ConflictDialog {
        id: conflictDialog
        onClosed: root.returnFocusToView()
        onChosen: policy => root.performTransfer(policy)
    }

    PropertiesDialog {
        id: propertiesDialog
        onClosed: root.returnFocusToView()
    }

    BatchRenameDialog {
        id: batchRenameDialog
        onClosed: root.returnFocusToView()
    }

    CompressDialog {
        id: compressDialog
        onClosed: root.returnFocusToView()
    }

    FolderPickerDialog {
        id: extractPicker

        property var pendingArchives: []

        acceptLabel: qsTr("Extract")
        onPicked: path => FileOperations.extractHere(pendingArchives, path)
        onClosed: root.returnFocusToView()
    }

    FolderPickerDialog {
        id: transferPicker

        property var pendingPaths: []
        property bool isMove: false

        acceptLabel: isMove ? qsTr("Move Here") : qsTr("Copy Here")
        onPicked: path => root.startTransfer(pendingPaths, path, isMove, false)
        onClosed: root.returnFocusToView()
    }

    // An extract hit an encrypted archive: ask, then replay with the answer.
    PromptDialog {
        id: passphraseDialog

        secret: true
        onAccepted_: text => FileOperations.providePassphrase(text)
        onRejected: FileOperations.declinePassphrase()
        onClosed: root.returnFocusToView()
    }

    Connections {
        target: FileOperations
        function onPassphraseNeeded(archiveName) {
            passphraseDialog.prompt =
                qsTr("\u201c%1\u201d is password-protected. Enter the password:")
                    .arg(archiveName);
            passphraseDialog.initialText = "";
            passphraseDialog.ask();
        }
    }

    // ---- mounting ---------------------------------------------------------

    Mounter {
        id: windowMounter

        // The tab that asked is reloaded once its filesystem is there. Only
        // the matching tab: the user may have moved on meanwhile.
        onMounted: location => {
            if (location === root.pendingServer) {
                // A server-bar connect: remember the address and go there.
                ServerStore.add(location);
                root.pendingServer = "";
                serverField.clear();
                if (root.currentTab)
                    root.currentTab.navigate(location);
                return;
            }
            if (root.currentTab && root.currentTab.path === location)
                root.currentTab.reload();
        }
        onMountFailed: (location, message) => {
            if (location === root.pendingServer)
                root.pendingServer = "";
            if (message !== "") {
                root.flash(qsTr("Could not mount: %1").arg(message));
            } else if (root.currentTab && root.currentTab.path === location) {
                // Cancelled from the dialog — leave the place, don't re-ask.
                root.currentTab.goBack();
            }
        }
        onPromptAborted: {
            credentialDialog.abort();
            mountQuestion.close();
        }
        onAskQuestion: (message, choices) => {
            mountQuestion.message = message;
            mountQuestion.choices = choices;
            mountQuestion.open();
        }
        onAskPassword: (message, defaultUser, defaultDomain, needsUsername, needsDomain, needsPassword, canAnonymous) => {
            credentialDialog.ask(message, defaultUser, defaultDomain,
                                 needsUsername, needsDomain, needsPassword, canAnonymous);
        }
    }

    Dialog {
        id: mountQuestion
        property string message: ""
        property var choices: []
        title: qsTr("Server verification")
        anchors.centerIn: Overlay.overlay
        width: Math.min(Sizes.px(500), root.width - Sizes.px(32))
        margins: Sizes.px(8) // crow-files
        height: Sizes.fitValue(implicitHeight, Overlay.overlay ? Overlay.overlay.height : 0) // crow-files
        modal: true
        closePolicy: Popup.CloseOnEscape
        standardButtons: Dialog.Cancel
        onRejected: windowMounter.cancelPassword()
        onClosed: root.returnFocusToView()
        Column {
            width: parent.width
            spacing: Sizes.px(12)
            Text {
                width: parent.width
                textFormat: Text.PlainText
                font.pixelSize: Sizes.body // crow-files: size tokens
                text: mountQuestion.message
                wrapMode: Text.Wrap
                color: Colors.text
            }
            Repeater {
                model: mountQuestion.choices
                Button {
                    required property int index
                    required property string modelData
                    width: parent.width
                    text: modelData
                    onClicked: {
                        windowMounter.answerQuestion(index);
                        mountQuestion.close();
                    }
                }
            }
        }
    }

    CredentialDialog {
        id: credentialDialog
        onClosed: root.returnFocusToView()
        onAnswered: (username, domain, password, anonymous, remember) =>
            windowMounter.providePassword(username, domain, password, anonymous, remember)
        onDismissed: windowMounter.cancelPassword()
    }

    // Properties of the selection, or of the folder being viewed when nothing
    // is selected — which is how you ask "how big is this folder?".
    function showProperties() {
        if (!currentTab)
            return;
        const paths = selection();
        propertiesDialog.show(paths.length > 0 ? paths : [currentTab.path]);
    }

    // Called from C++ for FileManager1's ShowItemProperties, so another
    // application's "Properties" button lands on the real dialog.
    function showPropertiesFor(paths) {
        if (paths.length > 0)
            propertiesDialog.show(paths);
    }

    // Trash does not exist on every filesystem — tmpfs has none. Rather than
    // leaving the user with a bare error, offer the thing they actually meant.
    ConfirmDialog {
        id: trashUnavailable
        onClosed: root.returnFocusToView()
        property var pending: []
        message: qsTr("These files can't be moved to the trash.")
        detail: qsTr("This location has no trash. Delete them permanently instead?")
        confirmText: qsTr("Delete permanently")
        onConfirmed: FileOperations.deletePermanently(pending)
    }

    Connections {
        target: FileOperations
        function onTrashUnavailable(paths, requester) {
            if (requester !== root || paths.length === 0)
                return;
            trashUnavailable.pending = paths;
            trashUnavailable.open();
        }
    }

    // ---- main menu (the hamburger) ----------------------------------------

    Menu {
        id: mainMenu

        MenuItem {
            text: qsTr("New Window")
            onTriggered: App.openWindow(root.currentTab ? root.currentTab.path : Platform.homePath())
        }

        MenuItem {
            text: qsTr("New Tab")
            onTriggered: root.addTab(root.currentTab ? root.currentTab.path : Platform.homePath())
        }

        MenuSeparator {}

        MenuItem {
            text: qsTr("Undo")
            enabled: FileOperations.canUndo
            onTriggered: FileOperations.undo()
        }

        MenuItem {
            text: qsTr("Redo")
            enabled: FileOperations.canRedo
            onTriggered: FileOperations.redo()
        }

        MenuSeparator {}

        MenuItem {
            text: qsTr("Preferences")
            onTriggered: preferencesDialog.open()
        }

        MenuItem {
            text: qsTr("Keyboard Shortcuts")
            onTriggered: shortcutsDialog.open()
        }

        // crow-files: the menu editor (menus.toml)
        MenuItem {
            text: qsTr("Edit Menus…")
            onTriggered: root.openMenuEditor()
        }

        // crow-files: the sidebar editor (sidebar.toml)
        MenuItem {
            text: qsTr("Edit Sidebar…")
            onTriggered: root.openSidebarEditor()
        }

        // crow-files: permanent network drives (phase 8)
        MenuItem {
            text: qsTr("Add Network Drive…")
            visible: Platform.crowControl !== null && Platform.crowControl.networkDrives.available
            height: visible ? implicitHeight : 0
            onTriggered: networkDriveDialog.ask()
        }

        MenuItem {
            text: qsTr("About Files")
            onTriggered: aboutDialog.open()
        }
    }

    // crow-files: Remove Network Drive (from the sidebar or Preferences).
    ConfirmDialog {
        id: removeDriveConfirm
        objectName: "crowRemoveDriveConfirm"
        property string driveId: ""
        detail: qsTr("It's taken out of this computer's drive list and the sidebar. Nothing on the server is deleted. "
                     + "Your admin password is asked for.")
        confirmText: qsTr("Remove")
        onClosed: root.returnFocusToView()
        onConfirmed: {
            // Not from inside it: the folder is about to go.
            const drives = Platform.crowControl.networkDrives;
            const id = driveId;
            if (root.currentTab && drives.driveAt(root.currentTab.path) === id)
                root.currentTab.navigate(Platform.homePath());
            drives.remove(id);
        }
    }

    // crow-files: Add Network Drive; the new drive opens once it's added.
    // The same dialog changes one.
    CrowNetworkDriveDialog {
        id: networkDriveDialog
        onClosed: root.returnFocusToView()
        onAdded: mountPoint => {
            root.flash(qsTr("Network drive added."));
            if (root.currentTab)
                root.currentTab.navigate(mountPoint);
        }
        onSaved: root.flash(qsTr("Network drive changed."))
    }
    Connections {
        target: Platform.crowControl ? Platform.crowControl.networkDrives : null
        function onAddRequested() { if (root.active) networkDriveDialog.ask(); }
        function onEditRequested(id) { if (root.active) networkDriveDialog.askEdit(id); }
        function onFinished(action, ok, error, mountPoint, cancelled) {
            if (action === "remove" && ok)
                root.flash(qsTr("Network drive removed."));
            else if (action === "remove" && !cancelled)
                root.flash(qsTr("Couldn't remove the network drive: %1").arg(error));
        }
    }

    // crow-files: the menu editor; "What's selected now" previews the window's selection.
    function openMenuEditor() {
        menuEditor.show(root.currentTab ? CrowMenus.contextFor(root.currentTab, {}) : {});
    }

    MenuEditorDialog {
        id: menuEditor
        onClosed: root.returnFocusToView()
    }

    // crow-files
    function openSidebarEditor() {
        sidebarEditor.show(sidebar.shown, root.currentTab ? root.currentTab.path : "");
    }

    CrowSidebarEditor {
        id: sidebarEditor
        onClosed: root.returnFocusToView()
    }

    PreferencesDialog {
        id: preferencesDialog
        onClosed: root.returnFocusToView()
        // crow-files: the editors' buttons in Preferences → Crow Files.
        onCrowEditorRequested: which => Qt.callLater(which === "menus" ? root.openMenuEditor
                                                     : which === "network-drive" ? networkDriveDialog.ask
                                                     : root.openSidebarEditor)
    }

    ShortcutsDialog {
        id: shortcutsDialog
        onClosed: root.returnFocusToView()
    }

    AboutDialog {
        id: aboutDialog
        onClosed: root.returnFocusToView()
    }

    VisibleColumnsDialog {
        id: visibleColumnsDialog
        onClosed: root.returnFocusToView()
    }

    // ---- view options menu ------------------------------------------------

    // Nautilus's view-options popover (the ▾ next to the view toggle): icon
    // size, the sort orders, hidden files. Sort state lives on the tab, so
    // this menu and the list view's column headers can never disagree.
    Menu {
        id: viewOptionsMenu

        // Sampled when the menu opens rather than bound: triggering a
        // checkable MenuItem writes `checked`, which would sever a binding
        // the first time any item was clicked.
        onAboutToShow: {
            const key = root.currentTab ? root.currentTab.sortKey : FileSortFilterModel.ByName;
            const desc = root.currentTab ? root.currentTab.sortDescending : false;
            sortAZ.checked = key === FileSortFilterModel.ByName && !desc;
            sortZA.checked = key === FileSortFilterModel.ByName && desc;
            sortNewest.checked = key === FileSortFilterModel.ByModified && desc;
            sortOldest.checked = key === FileSortFilterModel.ByModified && !desc;
            sortLargest.checked = key === FileSortFilterModel.BySize && desc;
            sortByType.checked = key === FileSortFilterModel.ByType && !desc;
            hiddenToggle.checked = root.showHidden;
            sidebarToggle.checked = root.sidebarVisible;
        }

        function setSort(key, descending) {
            if (!root.currentTab)
                return;
            root.currentTab.sortKey = key;
            root.currentTab.sortDescending = descending;
        }

        // Both views resize their icons, with separate sizes per tab.
        Item {
            implicitWidth: Sizes.px(220)
            implicitHeight: Sizes.px(36)

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Sizes.px(14)
                anchors.rightMargin: Sizes.px(6)
                spacing: 0

                Text {
                    textFormat: Text.PlainText
                    Layout.fillWidth: true
                    text: qsTr("Icon Size")
                    color: Colors.text
                    font.pixelSize: Sizes.text(13)
                }

                ToolbarButton {
                    symbol: "−"
                    tip: "Smaller icons" // crow-files: Ctrl+- now zooms everything
                    enabled: root.currentTab && root.currentTab.zoom > root.currentTab.minimumZoom
                    onTriggered: root.currentTab.zoomOut()
                }

                ToolbarButton {
                    symbol: "+"
                    tip: "Larger icons" // crow-files: Ctrl++ now zooms everything
                    enabled: root.currentTab && root.currentTab.zoom < root.currentTab.maximumZoom
                    onTriggered: root.currentTab.zoomIn()
                }
            }
        }

        MenuSeparator {}

        MenuItem { text: qsTr("Sort"); enabled: false }

        MenuItem {
            id: sortAZ
            text: qsTr("A-Z")
            checkable: true
            onTriggered: viewOptionsMenu.setSort(FileSortFilterModel.ByName, false)
        }

        MenuItem {
            id: sortZA
            text: qsTr("Z-A")
            checkable: true
            onTriggered: viewOptionsMenu.setSort(FileSortFilterModel.ByName, true)
        }

        MenuItem {
            id: sortNewest
            text: qsTr("Last Modified")
            checkable: true
            onTriggered: viewOptionsMenu.setSort(FileSortFilterModel.ByModified, true)
        }

        MenuItem {
            id: sortOldest
            text: qsTr("First Modified")
            checkable: true
            onTriggered: viewOptionsMenu.setSort(FileSortFilterModel.ByModified, false)
        }

        MenuItem {
            id: sortLargest
            text: qsTr("Size")
            checkable: true
            onTriggered: viewOptionsMenu.setSort(FileSortFilterModel.BySize, true)
        }

        MenuItem {
            id: sortByType
            text: qsTr("Type")
            checkable: true
            onTriggered: viewOptionsMenu.setSort(FileSortFilterModel.ByType, false)
        }

        MenuSeparator {
            visible: root.viewMode === "list"
            height: visible ? implicitHeight : 0
        }

        MenuItem {
            text: qsTr("Visible Columns…")
            visible: root.viewMode === "list"
            height: visible ? implicitHeight : 0
            onTriggered: visibleColumnsDialog.open()
        }

        MenuSeparator {}

        MenuItem {
            id: hiddenToggle
            text: qsTr("Show Hidden Files")
            checkable: true
            onTriggered: {
                if (root.currentTab)
                    root.currentTab.showHidden = !root.currentTab.showHidden;
            }
        }

        MenuItem {
            id: sidebarToggle
            text: qsTr("Show Sidebar")
            checkable: true
            onTriggered: root.toggleSidebar()
        }
    }

    // ---- path-bar menu ----------------------------------------------------

    // The pill's kebab: Nautilus 50's current-folder menu. Folder-scoped —
    // never about the selection, whatever is selected.
    Menu {
        id: pathBarMenu

        property var templateFiles: []
        property bool newDocumentShown: false

        onAboutToShow: {
            // Same trick as contextMenu: a submenu can't play the height:0
            // trick, so New Document is inserted/removed on each open.
            templateFiles = Platform.templates();
            const wantNewDocument = templateFiles.length > 0 && root.currentTab
                && root.currentTab.batchRenamable && Platform.isLocal(root.currentTab.path);
            if (wantNewDocument !== newDocumentShown) {
                if (wantNewDocument)
                    pathBarMenu.insertMenu(1, pathBarNewDocumentMenu);
                else
                    pathBarMenu.removeMenu(pathBarNewDocumentMenu);
                newDocumentShown = wantNewDocument;
            }
        }

        MenuItem {
            text: qsTr("New Folder…")
            enabled: root.currentTab !== null && root.viewWritable
            onTriggered: root.newFolder()
        }

        MenuItem {
            text: qsTr("Open With…")
            enabled: root.currentTab !== null
            onTriggered: {
                propertiesDialog.show([root.currentTab.path]);
                propertiesDialog.selectTab(2);
            }
        }

        MenuSeparator {}

        MenuItem {
            text: qsTr("Reload")
            enabled: root.currentTab !== null
            onTriggered: root.currentTab.reload()
        }

        MenuItem {
            text: qsTr("Copy Location")
            enabled: root.currentTab !== null
            onTriggered: Clipboard.copyText(root.currentTab.path)
        }

        MenuSeparator {}

        MenuItem {
            text: qsTr("Paste")
            enabled: Clipboard.hasFiles && root.currentTab !== null && root.viewWritable
            onTriggered: root.paste()
        }

        MenuItem {
            text: qsTr("Paste as Link")
            enabled: Clipboard.hasFiles && root.currentTab !== null
                     && root.currentTab.batchRenamable && Platform.isLocal(root.currentTab.path)
            onTriggered: FileOperations.createLink(Clipboard.paths(), root.currentTab.path)
        }

        MenuItem {
            text: qsTr("Select All")
            enabled: root.currentTab !== null
            onTriggered: root.currentTab.selectAll()
        }

        MenuSeparator {}

        MenuItem {
            text: qsTr("Properties")
            enabled: root.currentTab !== null
            onTriggered: propertiesDialog.show([root.currentTab.path])
        }
    }

    // Its New Document submenu — same template list and transfer flow as the
    // context menu's, but owned here: a Menu has one parent at a time.
    Menu {
        id: pathBarNewDocumentMenu
        title: qsTr("New Document")

        Instantiator {
            model: pathBarMenu.templateFiles
            MenuItem {
                required property var modelData
                text: modelData.name
                onTriggered: root.startTransfer([modelData.path],
                                                root.currentTab.path, false, false)
            }
            onObjectAdded: (index, object) => pathBarNewDocumentMenu.insertItem(index, object)
            onObjectRemoved: (index, object) => pathBarNewDocumentMenu.removeItem(object)
        }
    }

    // ---- crow-files: the tab menu (right-click a tab) ----------------------
    // omanta has none. Arranged by menus.toml's [menu.tab] (CrowMenus), like
    // the context menu; acts on the tab clicked, not necessarily the current
    // one.

    function closeOtherTabs(keep) {
        for (let i = tabModel.count - 1; i > keep; --i)
            tabModel.remove(i);
        if (keep > 0)
            tabModel.remove(0, keep);
        stack.currentIndex = 0;
    }

    function closeTabsToRight(index) {
        if (index + 1 < tabModel.count)
            tabModel.remove(index + 1, tabModel.count - index - 1);
        stack.currentIndex = Math.min(stack.currentIndex, tabModel.count - 1);
    }

    Menu {
        id: tabMenu
        objectName: "tabMenu"

        property int tabIndex: -1
        readonly property Item pane: {
            const slot = tabIndex >= 0 && tabIndex < tabsRepeater.count ? tabsRepeater.itemAt(tabIndex) : null;
            return slot ? slot.activePane : null;
        }
        readonly property string tabPath: pane ? pane.path : ""
        property var crowState: null
        property var crowLabels: ({})
        property var crowContext: ({})

        function openFor(index) {
            tabIndex = index;
            popup();
        }

        onAboutToShow: {
            crowContext = {
                folder: tabPath,
                items: tabPath !== "" ? [{ path: tabPath, isDir: true, contentType: "inode/directory" }] : [],
                available: {}
            };
            const context = crowContext;
            CrowMenus.arrange(tabMenu, "tab", context, entry => root.crowRunCommand(entry, context));
        }

        MenuItem {
            objectName: "crow:new-tab"
            text: CrowMenus.label(tabMenu, "new-tab", qsTr("New Tab"))
            onTriggered: root.addTab(tabMenu.tabPath !== "" ? tabMenu.tabPath : Platform.homePath())
        }

        MenuSeparator { objectName: "crow:|" }

        MenuItem {
            objectName: "crow:reload"
            text: CrowMenus.label(tabMenu, "reload", qsTr("Reload"))
            enabled: tabMenu.pane !== null
            onTriggered: tabMenu.pane.reload()
        }

        MenuItem {
            objectName: "crow:copy-location"
            text: CrowMenus.label(tabMenu, "copy-location", qsTr("Copy Location"))
            enabled: tabMenu.tabPath !== ""
            onTriggered: Clipboard.copyText(tabMenu.tabPath)
        }

        MenuSeparator { objectName: "crow:|" }

        MenuItem {
            objectName: "crow:close-other-tabs"
            text: CrowMenus.label(tabMenu, "close-other-tabs", qsTr("Close Other Tabs"))
            enabled: tabModel.count > 1
            onTriggered: root.closeOtherTabs(tabMenu.tabIndex)
        }

        MenuItem {
            objectName: "crow:close-tabs-to-right"
            text: CrowMenus.label(tabMenu, "close-tabs-to-right", qsTr("Close Tabs to the Right"))
            enabled: tabMenu.tabIndex >= 0 && tabMenu.tabIndex < tabModel.count - 1
            onTriggered: root.closeTabsToRight(tabMenu.tabIndex)
        }

        MenuItem {
            objectName: "crow:close-tab"
            text: CrowMenus.label(tabMenu, "close-tab", qsTr("Close Tab"))
            onTriggered: root.closeTab(tabMenu.tabIndex)
        }
    }

    // ---- context menu -----------------------------------------------------

    Menu {
        id: contextMenu
        objectName: "contextMenu"

        // Sampled when the menu opens: the bookmarks file has no notify
        // signal a binding could follow — and the user actions depend on
        // what is selected right now.
        property bool folderBookmarked: false
        property string terminalDir: ""
        property bool selectionStarred: false
        property bool selectionForgettable: false
        property bool selectionExtractable: false
        property var selectionActions: []
        property var actionPaths: []
        property var openWithApps: []
        property string openWithPath: ""
        property string openWithContentType: ""
        property var templateFiles: []
        property bool newDocumentShown: false
        // crow-files: menus.toml (qml/CrowMenus.qml)
        property var crowState: null
        property var crowLabels: ({})
        property var crowContext: ({})
        property bool crowNewDocument: false
        onAboutToShow: {
            folderBookmarked = root.currentTab
                ? sidebar.isBookmarked(root.currentTab.path) : false;
            actionPaths = root.selection();
            // One file, local or on a share. Folders open here, and several
            // files have no shared handler list. The type comes from the row
            // the listing already filled in, so the menu does not stat.
            const chosen = root.currentTab ? root.currentTab.singleSelection() : null;
            if (chosen && !chosen.isDir && chosen.path !== "") {
                openWithPath = chosen.path;
                openWithContentType = chosen.contentType;
                openWithApps = Platform.applicationsForType(chosen.contentType);
            } else {
                openWithPath = "";
                openWithContentType = "";
                openWithApps = [];
            }
            // Where Open in Terminal lands: one selected local folder is
            // itself the place; one selected local file means its folder —
            // which in Recent is the target file's real location, since the
            // selection resolves to targets there; otherwise the folder
            // being viewed, when a shell can cd to it.
            if (actionPaths.length === 1 && Platform.isLocal(actionPaths[0]))
                terminalDir = Platform.isDir(actionPaths[0])
                            ? actionPaths[0] : Platform.parentPath(actionPaths[0]);
            else
                terminalDir = root.currentTab && Platform.isLocal(root.currentTab.path)
                            ? root.currentTab.path : "";
            selectionStarred = StarredStore.allStarred(actionPaths);
            selectionForgettable = root.viewingNetwork && ServerStore.allKnown(actionPaths);
            selectionExtractable = root.currentTab && root.currentTab.batchRenamable
                && Platform.isLocal(root.currentTab.path)
                && root.currentTab.selectionAllArchives();
            const hiddenActions = Settings.hiddenActions;
            selectionActions = UserActions.actionsFor(actionPaths)
                .filter(action => !hiddenActions.includes(action.id));

            // New Document exists only while ~/Templates has files and the
            // view is a real local directory — hidden otherwise, as
            // Nautilus. A submenu can't play the height:0 trick, so it is
            // inserted after New Folder / removed on each open.
            templateFiles = Platform.templates();
            const wantNewDocument = templateFiles.length > 0 && root.currentTab
                && root.currentTab.batchRenamable && Platform.isLocal(root.currentTab.path);
            // crow-files: New Document joins the menu once and stays;
            // CrowMenus.arrange sets it aside when there are no templates.
            if (!newDocumentShown) {
                contextMenu.addMenu(newDocumentMenu);
                newDocumentShown = true;
            }
            crowNewDocument = wantNewDocument;

            // crow-files: order, names and extra items from menus.toml.
            crowContext = CrowMenus.contextFor(root.currentTab, { "new-document": wantNewDocument });
            CrowMenus.arrange(contextMenu,
                              Platform.crowMenus ? Platform.crowMenus.menuFor(crowContext) : "file",
                              crowContext, entry => root.crowRunCommand(entry, crowContext));
        }

        MenuItem {
            objectName: "crow:open" // crow-files: menus.toml
            text: CrowMenus.label(contextMenu, "open", "Open")
            enabled: root.currentTab && root.currentTab.selectionCount > 0
            onTriggered: root.currentTab.activate(root.currentTab.currentIndex)
        }

        // Nautilus's Open With submenu: the apps registered for this file's
        // type, then the full chooser. A static submenu rather than an
        // inserted/removed one: it stays put, greyed out when the selection
        // is not one file.
        Menu {
            id: openWithMenu
            objectName: "crow:open-with" // crow-files: menus.toml
            title: CrowMenus.label(contextMenu, "open-with", qsTr("Open With"))
            enabled: contextMenu.openWithPath !== ""

            Instantiator {
                model: contextMenu.openWithApps
                delegate: MenuItem {
                    required property var modelData
                    text: modelData.name
                    icon.source: modelData.iconSource
                    onTriggered: Platform.openWithType(modelData.id, contextMenu.openWithContentType,
                                                        [contextMenu.openWithPath])
                }
                onObjectAdded: (index, object) => openWithMenu.insertItem(index, object)
                onObjectRemoved: (index, object) => openWithMenu.removeItem(object)
            }

            MenuSeparator {
                visible: contextMenu.openWithApps.length > 0
                height: visible ? implicitHeight : 0
            }

            MenuItem {
                text: qsTr("Other Application…")
                onTriggered: {
                    propertiesDialog.show([contextMenu.openWithPath]);
                    propertiesDialog.selectTab(2);
                }
            }
        }

        MenuItem {
            objectName: "crow:preview" // crow-files: menus.toml
            text: CrowMenus.label(contextMenu, "preview", qsTr("Preview"))
            enabled: root.currentTab && root.currentTab.selectionCount === 1
            onTriggered: root.currentTab.preview(false)
        }

        MenuSeparator { objectName: "crow:|" } // crow-files: menus.toml places its own

        MenuItem {
            objectName: "crow:open-in-terminal" // crow-files: menus.toml
            text: CrowMenus.label(contextMenu, "open-in-terminal", "Open in Terminal")
            // A terminal needs a working directory; the sampled terminalDir
            // is empty when there is nowhere local to land (trash://, an
            // unresolved remote view).
            enabled: contextMenu.terminalDir !== ""
            onTriggered: Platform.openTerminal(contextMenu.terminalDir)
        }

        MenuItem {
            objectName: "crow:open-in-new-tab" // crow-files: menus.toml
            text: CrowMenus.label(contextMenu, "open-in-new-tab", "Open in New Tab")
            enabled: root.currentTab && root.currentTab.selectionCount === 1
            onTriggered: {
                const selected = root.currentTab.selectedPaths();
                if (selected.length === 1 && Platform.isDir(selected[0]))
                    root.addTab(selected[0]);
            }
        }

        MenuItem {
            objectName: "crow:bookmark" // crow-files: menus.toml
            text: CrowMenus.label(contextMenu, "bookmark", contextMenu.folderBookmarked ? qsTr("Remove Bookmark") : qsTr("Bookmark This Folder"))
            enabled: root.folderBookmarkable
            onTriggered: root.toggleBookmark()
        }

        MenuItem {
            // Nautilus's star toggle: Star when anything in the selection is
            // unstarred, Unstar only when the whole selection is starred.
            objectName: "crow:star" // crow-files: menus.toml
            text: CrowMenus.label(contextMenu, "star", contextMenu.selectionStarred ? qsTr("Unstar") : qsTr("Star"))
            // Local folders, the Starred view itself and Recent (paths in
            // both resolve to the real files); trash rows have nothing to pin.
            enabled: root.currentTab && root.currentTab.selectionCount > 0
                     && (Platform.isLocal(root.currentTab.path)
                         || root.currentTab.path === "starred:///"
                         || root.viewingRecent)
            onTriggered: {
                if (contextMenu.selectionStarred)
                    StarredStore.unstar(contextMenu.actionPaths);
                else
                    StarredStore.star(contextMenu.actionPaths);
            }
        }

        MenuSeparator { objectName: "crow:|" } // crow-files: menus.toml places its own

        MenuItem {
            objectName: "crow:cut" // crow-files: menus.toml
            text: CrowMenus.label(contextMenu, "cut", qsTr("Cut"))
            enabled: root.currentTab && root.currentTab.selectionCount > 0
            onTriggered: Clipboard.cutFiles(root.selection())
        }

        MenuItem {
            objectName: "crow:copy" // crow-files: menus.toml
            text: CrowMenus.label(contextMenu, "copy", qsTr("Copy"))
            enabled: root.currentTab && root.currentTab.selectionCount > 0
            onTriggered: Clipboard.copyFiles(root.selection())
        }

        MenuItem {
            // The selection's paths as plain text, one per line — the
            // per-file twin of the path bar's Copy Location.
            objectName: "crow:copy-path" // crow-files: menus.toml
            text: CrowMenus.label(contextMenu, "copy-path", qsTr("Copy Path"))
            enabled: root.currentTab && root.currentTab.selectionCount > 0
            onTriggered: Clipboard.copyText(root.selection().join("\n"))
        }

        MenuItem {
            objectName: "crow:paste" // crow-files: menus.toml
            text: CrowMenus.label(contextMenu, "paste", qsTr("Paste"))
            enabled: Clipboard.hasFiles && root.viewWritable
            onTriggered: root.paste()
        }

        MenuItem {
            objectName: "crow:move-to" // crow-files: menus.toml
            text: CrowMenus.label(contextMenu, "move-to", qsTr("Move to…"))
            enabled: root.currentTab && root.currentTab.selectionCount > 0
            onTriggered: root.transferSelectedTo(true)
        }

        MenuItem {
            objectName: "crow:copy-to" // crow-files: menus.toml
            text: CrowMenus.label(contextMenu, "copy-to", qsTr("Copy to…"))
            enabled: root.currentTab && root.currentTab.selectionCount > 0
            onTriggered: root.transferSelectedTo(false)
        }

        MenuItem {
            // Nautilus's optional Create Link action — hidden until the
            // preference turns it on.
            objectName: "crow:create-link" // crow-files: menus.toml
            text: CrowMenus.label(contextMenu, "create-link", qsTr("Create Link"))
            visible: Settings.showCreateLink
            height: visible ? implicitHeight : 0
            enabled: root.currentTab && root.currentTab.selectionCount > 0
                     && root.currentTab.batchRenamable && Platform.isLocal(root.currentTab.path)
            onTriggered: FileOperations.createLink(root.selection(), root.currentTab.path)
        }

        MenuSeparator { objectName: "crow:|" } // crow-files: menus.toml places its own

        MenuItem {
            objectName: "crow:new-folder" // crow-files: menus.toml
            text: CrowMenus.label(contextMenu, "new-folder", qsTr("New Folder"))
            enabled: root.viewWritable
            onTriggered: root.newFolder()
        }

        MenuItem {
            objectName: "crow:rename" // crow-files: menus.toml
            text: CrowMenus.label(contextMenu, "rename", qsTr("Rename…"))
            // One item renames inline; several open batch rename, which
            // needs a real directory under it. Recent rows are pointers —
            // nothing there is renamable.
            enabled: root.currentTab && !root.viewingRecent
                     && (root.currentTab.selectionCount === 1
                     || (root.currentTab.selectionCount > 1 && root.currentTab.batchRenamable))
            onTriggered: root.renameSelected()
        }

        MenuItem {
            objectName: "crow:compress" // crow-files: menus.toml
            text: CrowMenus.label(contextMenu, "compress", qsTr("Compress…"))
            enabled: root.currentTab && root.currentTab.selectionCount > 0
                     && root.currentTab.batchRenamable && Platform.isLocal(root.currentTab.path)
            onTriggered: root.compressSelected()
        }

        MenuItem {
            objectName: "crow:extract-here" // crow-files: menus.toml
            text: CrowMenus.label(contextMenu, "extract-here", qsTr("Extract Here"))
            visible: contextMenu.selectionExtractable
            height: visible ? implicitHeight : 0
            onTriggered: root.extractSelected()
        }

        MenuItem {
            objectName: "crow:extract-to" // crow-files: menus.toml
            text: CrowMenus.label(contextMenu, "extract-to", qsTr("Extract to…"))
            visible: contextMenu.selectionExtractable
            height: visible ? implicitHeight : 0
            onTriggered: root.extractSelectedTo()
        }

        MenuItem {
            // Nautilus's label for dropping a server from the known list.
            // Only for remembered servers — a discovered or mounted row has
            // nothing here to forget.
            objectName: "crow:forget-connection" // crow-files: menus.toml
            text: CrowMenus.label(contextMenu, "forget-connection", qsTr("Forget Connection"))
            visible: root.viewingNetwork
            height: visible ? implicitHeight : 0
            enabled: contextMenu.selectionForgettable
            onTriggered: ServerStore.remove(contextMenu.actionPaths)
        }

        MenuItem {
            objectName: "crow:restore" // crow-files: menus.toml
            text: CrowMenus.label(contextMenu, "restore", qsTr("Restore from Trash"))
            visible: root.viewingTrash
            height: visible ? implicitHeight : 0
            enabled: root.currentTab && root.currentTab.selectionCount > 0
            onTriggered: root.restoreSelected()
        }

        MenuItem {
            objectName: "crow:empty-trash" // crow-files: menus.toml
            text: CrowMenus.label(contextMenu, "empty-trash", qsTr("Empty Trash…"))
            visible: root.viewingTrash
            height: visible ? implicitHeight : 0
            enabled: root.visibleCount > 0
            onTriggered: emptyTrashConfirm.open()
        }

        MenuItem {
            objectName: "crow:trash" // crow-files: menus.toml
            text: CrowMenus.label(contextMenu, "trash", qsTr("Move to Trash"))
            visible: !root.viewingTrash
            height: visible ? implicitHeight : 0
            enabled: root.currentTab && root.currentTab.selectionCount > 0
            onTriggered: root.trashSelected()
        }

        MenuItem {
            objectName: "crow:delete" // crow-files: menus.toml
            text: CrowMenus.label(contextMenu, "delete", qsTr("Delete Permanently…"))
            // Nautilus hides this behind a preference — except in the trash,
            // where permanent delete is the only kind there is. Shift+Delete
            // works regardless, as the preference dialog says.
            visible: root.viewingTrash || Settings.showDeletePermanently
            height: visible ? implicitHeight : 0
            enabled: root.currentTab && root.currentTab.selectionCount > 0
            onTriggered: root.deleteSelected()
        }

        MenuSeparator { objectName: "crow:|" } // crow-files: menus.toml places its own

        MenuItem {
            objectName: "crow:properties" // crow-files: menus.toml
            text: CrowMenus.label(contextMenu, "properties", qsTr("Properties"))
            onTriggered: root.showProperties()
        }

        MenuSeparator { objectName: "crow:|" } // crow-files: menus.toml places its own

        MenuItem {
            objectName: "crow:show-hidden" // crow-files: menus.toml
            text: CrowMenus.label(contextMenu, "show-hidden", root.currentTab && root.currentTab.showHidden ? "Hide Hidden Files" : "Show Hidden Files")
            onTriggered: root.currentTab.showHidden = !root.currentTab.showHidden
        }

        MenuItem {
            objectName: "crow:reload" // crow-files: menus.toml
            text: CrowMenus.label(contextMenu, "reload", "Reload")
            onTriggered: root.currentTab.reload()
        }

        MenuSeparator {
            objectName: "crow:|" // crow-files: menus.toml places its own
            visible: contextMenu.selectionActions.length > 0
            height: visible ? implicitHeight : 0
        }

        // The user actions (transcode, omarchy-send, …) — declarative TOML
        // files, the replacement for the nautilus-python extensions.
        // Instantiated fresh from whatever aboutToShow computed; addItem
        // appends after the static entries above.
        Instantiator {
            model: contextMenu.selectionActions
            delegate: MenuItem {
                required property var modelData
                text: modelData.label
                onTriggered: UserActions.run(modelData.id, contextMenu.actionPaths,
                                             Settings.actionOption(modelData.id))
            }
            onObjectAdded: (index, object) => contextMenu.addItem(object)
            onObjectRemoved: (index, object) => contextMenu.removeItem(object)
        }
    }

    // The New Document submenu — one item per file in ~/Templates, copied
    // into the folder being viewed through the shared transfer flow (so a
    // name clash gets the conflict dialog and the copy is one Ctrl+Z).
    // Declared outside contextMenu: the parent menu inserts and removes it
    // in onAboutToShow, because Nautilus hides the entry entirely when
    // there are no templates.
    Menu {
        id: newDocumentMenu
        objectName: "crow:new-document" // crow-files: menus.toml
        title: CrowMenus.label(contextMenu, "new-document", qsTr("New Document"))

        Instantiator {
            model: contextMenu.templateFiles
            MenuItem {
                required property var modelData
                text: modelData.name
                onTriggered: root.startTransfer([modelData.path],
                                                root.currentTab.path, false, false)
            }
            onObjectAdded: (index, object) => newDocumentMenu.insertItem(index, object)
            onObjectRemoved: (index, object) => newDocumentMenu.removeItem(object)
        }
    }

    // ---- mouse back/forward ----------------------------------------------

    // Buttons 8 and 9 on a mouse are back and forward everywhere else on the
    // desktop; a file manager that ignores them feels broken.
    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.BackButton | Qt.ForwardButton
        z: 100
        onPressed: mouse => {
            if (!root.currentTab) {
                mouse.accepted = false;
                return;
            }
            if (mouse.button === Qt.BackButton)
                root.currentTab.goBack();
            else if (mouse.button === Qt.ForwardButton)
                root.currentTab.goForward();
        }
    }

    // ---- shortcuts --------------------------------------------------------

    Shortcut { sequence: "Ctrl+T"; onActivated: root.addTab(root.currentTab ? root.currentTab.path : Platform.homePath()) }
    Shortcut { sequence: "Ctrl+W"; onActivated: root.closeTab(stack.currentIndex) }
    Shortcut { sequence: "Ctrl+N"; onActivated: App.openWindow(root.currentTab ? root.currentTab.path : Platform.homePath()) }
    Shortcut { sequence: "Ctrl+Shift+W"; onActivated: root.close() }
    Shortcut { sequence: "Ctrl+Tab"; onActivated: root.cycleTab(1) }
    Shortcut { sequence: "Ctrl+Shift+Tab"; onActivated: root.cycleTab(-1) }
    Shortcut { sequence: "Ctrl+PgDown"; onActivated: root.cycleTab(1) }
    Shortcut { sequence: "Ctrl+PgUp"; onActivated: root.cycleTab(-1) }

    Shortcut { sequence: "Alt+Left"; onActivated: if (root.currentTab) root.currentTab.goBack() }
    Shortcut { sequence: "Alt+Right"; onActivated: if (root.currentTab) root.currentTab.goForward() }
    Shortcut { sequence: "Alt+Up"; onActivated: if (root.currentTab) root.currentTab.goUp() }
    Shortcut { sequence: "Alt+Home"; onActivated: if (root.currentTab) root.currentTab.navigate(Platform.homePath()) }

    // Split view: F3 toggles the second pane, F6 moves the keyboard (and the
    // chrome) between panes — the classic dual-pane bindings.
    Shortcut { sequence: "F3"; onActivated: if (root.currentSlot) root.currentSlot.toggleSplit() }
    Shortcut { sequence: "F6"; onActivated: if (root.currentSlot) root.currentSlot.cyclePane() }

    Shortcut { sequence: "F9"; onActivated: root.toggleSidebar() }
    // Only while the sidebar is slid over or its bookmarks are being
    // reordered; otherwise Escape stays the views'.
    Shortcut {
        sequence: "Escape"
        enabled: root.sidebarOverlayOpen || sidebar.reorderMode
        onActivated: {
            if (sidebar.reorderMode)
                sidebar.reorderMode = false;
            else
                root.sidebarOverlayOpen = false;
        }
    }

    // While the sidebar's bookmarks are being reordered, a press anywhere but
    // on a bookmark ends it — and goes no further, so the same press can't
    // also open or select something.
    MouseArea {
        id: reorderCatcher

        anchors.fill: parent
        z: 100
        enabled: sidebar.reorderMode
        acceptedButtons: Qt.AllButtons
        onPressed: mouse => {
            if (sidebar.isOverBookmark(reorderCatcher, mouse.x, mouse.y))
                mouse.accepted = false;
            else
                sidebar.reorderMode = false;
        }
    }
    Shortcut { sequence: "Ctrl+D"; onActivated: root.toggleBookmark() }
    Shortcut { sequence: "Ctrl+F"; onActivated: root.openSearch() }
    Shortcut { sequence: "Ctrl+Shift+F"; onActivated: root.toggleSearchContent() }
    Shortcut { sequence: "Ctrl+L"; onActivated: pathBar.beginEditing() }
    Shortcut { sequence: "Ctrl+H"; onActivated: if (root.currentTab) root.currentTab.showHidden = !root.currentTab.showHidden }
    Shortcut { sequence: "Ctrl+A"; onActivated: if (root.currentTab) root.currentTab.selectAll() }
    Shortcut { sequence: "Ctrl+R"; onActivated: if (root.currentTab) root.currentTab.reload() }
    Shortcut { sequence: "F5"; onActivated: if (root.currentTab) root.currentTab.reload() }

    Shortcut { sequence: "Delete"; onActivated: root.trashSelected() }
    Shortcut { sequence: "Shift+Delete"; onActivated: root.deleteSelected() }
    Shortcut { sequence: "F2"; onActivated: root.renameSelected() }
    Shortcut { sequence: "Ctrl+C"; onActivated: Clipboard.copyFiles(root.selection()) }
    Shortcut { sequence: "Ctrl+X"; onActivated: Clipboard.cutFiles(root.selection()) }
    Shortcut { sequence: "Ctrl+V"; onActivated: root.paste() }
    Shortcut { sequence: "Ctrl+Z"; onActivated: FileOperations.undo() }
    Shortcut { sequence: "Ctrl+Shift+Z"; onActivated: FileOperations.redo() }
    Shortcut { sequence: "Ctrl+Shift+N"; onActivated: root.newFolder() }

    // Ctrl+I is Nautilus's; Alt+Return is what the rest of the desktop uses.
    Shortcut { sequence: "Ctrl+I"; onActivated: root.showProperties() }
    Shortcut { sequence: "Alt+Return"; onActivated: root.showProperties() }

    Shortcut { sequence: "Ctrl+,"; onActivated: preferencesDialog.open() }
    Shortcut { sequence: "Ctrl+?"; onActivated: shortcutsDialog.open() }

    Shortcut { sequence: "Ctrl+1"; onActivated: root.setViewMode("list") }
    Shortcut { sequence: "Ctrl+2"; onActivated: root.setViewMode("icon") }
    // crow-files: Ctrl +/−/0 zoom text and icons in every window (was: icon size only).
    Shortcut { sequence: "Ctrl++"; onActivated: Sizes.appearance.zoomIn() }
    Shortcut { sequence: "Ctrl+="; onActivated: Sizes.appearance.zoomIn() }
    Shortcut { sequence: "Ctrl+-"; onActivated: Sizes.appearance.zoomOut() }
    Shortcut { sequence: "Ctrl+0"; onActivated: Sizes.appearance.resetZoom() }

    // The drop hint: a small label just above the drag image saying what
    // letting go will do here — "Move to “Photos”", "Copy to “Photos”",
    // "Move to Trash" — kept current with the modifier keys by DragDrop.
    // The drag image is the compositor's: some draw the 56 px card with the
    // hot spot (28 px in) under the pointer, some with its top-left corner
    // there. Above the pointer clears it either way, and the region above a
    // drop target is never itself one, so clamping to the window never puts
    // the label under the card.
    Rectangle {
        id: dropHint

        readonly property int gap: 6

        z: 1000
        visible: DragDrop.active && DragDrop.text !== ""
        x: Math.max(gap, Math.min(DragDrop.x - Sizes.px(28), root.width - width - gap))
        y: Math.max(gap, Math.min(DragDrop.y - Sizes.px(28) - gap - height, root.height - height - gap))
        width: dropHintLabel.implicitWidth + Sizes.px(20)
        height: Sizes.px(24)
        radius: Colors.radius
        // Opaque like the drag card: a hint must not fade with the window.
        color: Qt.alpha(Colors.chrome, 1)
        border.color: Colors.border
        border.width: Sizes.line

        Text {
            id: dropHintLabel

            textFormat: Text.PlainText
            anchors.centerIn: parent
            text: DragDrop.text
            color: Colors.text
            font.pixelSize: Sizes.text(12)
        }
    }
    CrowOverlay {} // crow-files: Ctrl + scroll, zoom percentage, settings notice
}
