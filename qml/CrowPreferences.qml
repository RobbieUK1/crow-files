import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Omanta.Runtime

// crow-files: Preferences → Crow Files (phase 6 step 1): zoom, the sidebar's
// width, the menu and sidebar editors, background thumbnails (crow-thumbd:
// status, pause, check now, watched folders) and the Omarchy bar widget.
// Placed at the end of omanta's PreferencesDialog; styled like its rows.
Column {
    id: root
    objectName: "crowPreferences"
    spacing: Sizes.px(8)

    // "menus" or "sidebar": Preferences closes and the window opens it.
    signal editorRequested(string which)

    readonly property QtObject appearance: Sizes.appearance
    readonly property QtObject control: Platform.crowControl
    readonly property int controlWidth: Sizes.px(190)
    property string watchProblem: ""
    readonly property QtObject drives: control ? control.networkDrives : null
    property string armedDrive: ""   // the drive whose Remove was clicked once
    property string driveProblem: ""
    onVisibleChanged: { armedDrive = ""; if (visible && drives) drives.refresh(); }

    // Status while Preferences is open; the service is asked, never waited on.
    Timer {
        interval: 3000
        repeat: true
        triggeredOnStart: true
        running: root.visible && root.control !== null
        onTriggered: root.control.refresh()
    }

    component CrowRow: Rectangle {
        default property alias content: rowLayout.data
        property string label: ""
        property string note: ""
        width: parent ? parent.width : 0
        // Grows with a note that wraps, at any zoom.
        height: Math.max(Sizes.px(52), rowLayout.implicitHeight + Sizes.px(20))
        radius: Colors.radius
        color: Qt.alpha(Colors.window, 1)
        border.color: Colors.border
        border.width: Sizes.line

        RowLayout {
            id: rowLayout
            anchors.fill: parent
            anchors.leftMargin: Sizes.px(14)
            anchors.rightMargin: Sizes.px(14)
            spacing: Sizes.px(8)

            ColumnLayout {
                Layout.fillWidth: true
                spacing: Sizes.px(2)
                Text {
                    textFormat: Text.PlainText
                    Layout.fillWidth: true
                    text: label
                    color: Colors.text
                    font.pixelSize: Sizes.text(13)
                    elide: Text.ElideRight
                }
                Text {
                    textFormat: Text.PlainText
                    Layout.fillWidth: true
                    visible: note !== ""
                    text: note
                    color: Colors.textDim
                    font.pixelSize: Sizes.text(11)
                    wrapMode: Text.WordWrap
                }
            }
        }
    }

    component CrowSwitch: Switch {
        // omanta's Preferences switch (PreferencesDialog.qml PrefSwitch).
        // Align the visible indicator with the dropdowns' right edge.
        padding: 0
        leftPadding: Sizes.px(12)
        spacing: 0
        implicitHeight: Sizes.px(32)

        // Nautilus's switch: a pill that fills with the accent when on, a
        // round knob that slides across. The stock indicator was two grey
        // squares that read the same on or off on a dark palette.
        indicator: Rectangle {
            implicitWidth: Sizes.px(44)
            implicitHeight: Sizes.px(24)
            x: parent.width - width
            y: (parent.height - height) / 2
            radius: height / 2
            color: parent.checked ? Colors.accent : Colors.hover
            border.color: parent.checked ? Colors.accent : Colors.border
            border.width: Sizes.line

            Behavior on color { ColorAnimation { duration: 120 } }

            Rectangle {
                width: Sizes.px(18)
                height: Sizes.px(18)
                radius: Sizes.px(9)
                y: (parent.height - height) / 2
                x: parent.parent.checked ? parent.width - width - Sizes.px(3) : Sizes.px(3)
                color: parent.parent.checked ? "#ffffff" : Colors.text

                Behavior on x { NumberAnimation { duration: 120 } }
            }
        }
    }

    component Title: Text {
        width: parent ? parent.width : 0
        textFormat: Text.PlainText
        color: Colors.text
        font.pixelSize: Sizes.text(14)
        font.bold: true
        topPadding: Sizes.px(16)
    }

    component Caption: Text {
        width: parent ? parent.width : 0
        textFormat: Text.PlainText
        color: Colors.textDim
        font.pixelSize: Sizes.text(12)
        wrapMode: Text.WordWrap
        bottomPadding: Sizes.px(4)
    }

    // ---- Crow Files ------------------------------------------------------------

    Title { text: qsTr("Crow Files") }

    CrowRow {
        label: qsTr("Zoom")
        note: qsTr("Ctrl + and Ctrl − change it from any window; Ctrl 0 resets it.")
        Slider {
            id: zoomSlider
            objectName: "crowZoomSlider"
            Layout.preferredWidth: root.controlWidth - Sizes.px(60)
            from: root.appearance ? root.appearance.minimumZoom : 50
            to: root.appearance ? root.appearance.maximumZoom : 300
            stepSize: 10
            snapMode: Slider.SnapAlways
            value: root.appearance ? root.appearance.zoomPercent : 100
            // Applied on release: every size in the window changes with it.
            onPressedChanged: if (!pressed && root.appearance) root.appearance.zoomPercent = Math.round(value)
        }
        Text {
            textFormat: Text.PlainText
            Layout.preferredWidth: Sizes.px(44)
            horizontalAlignment: Text.AlignRight
            text: Math.round(zoomSlider.value) + "%"
            color: Colors.text
            font.pixelSize: Sizes.text(12)
        }
        Button {
            text: qsTr("Reset")
            enabled: root.appearance && root.appearance.zoomPercent !== 100
            onClicked: root.appearance.resetZoom()
        }
    }

    CrowRow {
        label: qsTr("Sidebar Width")
        note: qsTr("Drag the sidebar's edge to change it; double-click the edge to reset.")
        Text {
            textFormat: Text.PlainText
            text: root.appearance ? qsTr("%1 px").arg(root.appearance.sidebarWidth) : ""
            color: Colors.text
            font.pixelSize: Sizes.text(12)
        }
        Button {
            text: qsTr("Reset")
            enabled: root.appearance && root.appearance.sidebarWidth !== root.appearance.defaultSidebarWidth
            onClicked: root.appearance.sidebarWidth = root.appearance.defaultSidebarWidth
        }
    }

    CrowRow {
        label: qsTr("Right-Click Menus")
        note: qsTr("Hide, move and rename items; add your own commands.")
        Button {
            objectName: "crowEditMenus"
            text: qsTr("Edit Menus…")
            onClicked: root.editorRequested("menus")
        }
    }

    CrowRow {
        label: qsTr("Sidebar")
        note: qsTr("Sections, entries, your own folders and saved searches.")
        Button {
            objectName: "crowEditSidebar"
            text: qsTr("Edit Sidebar…")
            onClicked: root.editorRequested("sidebar")
        }
    }

    // ---- all settings as one file -------------------------------------------

    readonly property QtObject backup: Platform.crowBackup
    property string backupMessage: ""
    property bool backupFailed: false
    property bool importing: false

    Connections {
        target: root.backup
        function onFinished(ok, message) {
            root.backupFailed = !ok;
            root.backupMessage = message;
            if (ok)
                root.importing = false;
        }
        function onFound(path) {
            importField.text = path !== "" ? path : "~/";
            if (path === "")
                root.backupMessage = qsTr("No “Crow Files settings” file found in Documents or Downloads: type where it is.");
        }
    }

    CrowRow {
        label: qsTr("All Settings")
        note: qsTr("Every Crow Files setting in one file: to keep, or to set up another computer the same way.")
        Button {
            objectName: "crowExport"
            text: qsTr("Export")
            enabled: root.backup && !root.backup.busy
            onClicked: {
                root.importing = false;
                root.backupMessage = "";
                root.backup.exportTo(root.backup.suggestedExportPath());
            }
        }
        Button {
            objectName: "crowImport"
            text: qsTr("Import…")
            enabled: root.backup && !root.backup.busy && !root.importing
            onClicked: {
                root.backupMessage = "";
                importField.text = "";
                root.importing = true;
                root.backup.findLatest();
            }
        }
    }

    // Stacked: a path is long, and the dialog narrow.
    Rectangle {
        visible: root.importing
        width: parent ? parent.width : 0
        height: importColumn.implicitHeight + Sizes.px(24)
        radius: Colors.radius
        color: Qt.alpha(Colors.window, 1)
        border.color: Colors.border
        border.width: Sizes.line

        ColumnLayout {
            id: importColumn
            anchors.fill: parent
            anchors.margins: Sizes.px(12)
            anchors.leftMargin: Sizes.px(14)
            anchors.rightMargin: Sizes.px(14)
            spacing: Sizes.px(8)

            Text {
                textFormat: Text.PlainText
                Layout.fillWidth: true
                text: qsTr("Import From")
                color: Colors.text
                font.pixelSize: Sizes.text(13)
            }
            Text {
                textFormat: Text.PlainText
                Layout.fillWidth: true
                text: qsTr("Replaces your settings with the file's. The ones replaced are kept, with “.before-import” added to their names.")
                color: Colors.textDim
                font.pixelSize: Sizes.text(11)
                wrapMode: Text.WordWrap
            }
            TextField {
                id: importField
                objectName: "crowImportField"
                Layout.fillWidth: true
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: Sizes.px(8)
                Item { Layout.fillWidth: true }
                Button {
                    text: qsTr("Cancel")
                    onClicked: { root.importing = false; root.backupMessage = ""; }
                }
                Button {
                    objectName: "crowImportGo"
                    text: qsTr("Replace My Settings")
                    enabled: importField.text.trim() !== "" && importField.text.trim() !== "~/" && root.backup && !root.backup.busy
                    onClicked: root.backup.importFrom(importField.text)
                }
            }
        }
    }
    Caption {
        objectName: "crowBackupMessage"
        visible: text !== ""
        color: root.backupFailed ? Colors.error : Colors.textDim
        text: root.backupMessage
    }

    // ---- background thumbnails -----------------------------------------------

    Title { text: qsTr("Background Thumbnails") }
    Caption {
        text: qsTr("Crow Files keeps thumbnails ready for the folders below, even when no window is open, so Google Drive and NAS folders open with their pictures already there.")
    }

    CrowRow {
        objectName: "crowThumbStatus"
        label: qsTr("Status")
        note: root.control ? (root.control.serviceRunning ? root.control.summary
                              : qsTr("Not running. To start it: systemctl --user enable --now crow-thumbd"))
                           : ""
        Button {
            text: qsTr("Check Now")
            enabled: root.control && root.control.serviceRunning && !root.control.paused
            onClicked: root.control.scanNow()
            ToolTip.visible: hovered
            ToolTip.text: qsTr("Look for new pictures in the watched folders now")
            ToolTip.delay: 600
        }
    }

    CrowRow {
        label: qsTr("Pause Background Thumbnails")
        note: qsTr("Thumbnails for the folders you open still appear.")
        CrowSwitch {
            id: pauseSwitch
            objectName: "crowPauseSwitch"
            checked: root.control ? root.control.paused : false
            onToggled: root.control.setPaused(checked)
        }
    }

    Repeater {
        model: root.control ? root.control.watches : []
        delegate: CrowRow {
            required property var modelData
            objectName: "crowWatchRow"
            label: modelData.display
            note: modelData.paused ? qsTr("Paused")
                : modelData.offline ? qsTr("Offline")
                : modelData.files >= 0
                  ? (modelData.queued > 0 ? qsTr("%1 pictures and videos, %2 still to do").arg(modelData.files).arg(modelData.queued)
                                          : qsTr("%1 pictures and videos").arg(modelData.files))
                  : ""
            Button {
                text: modelData.paused ? qsTr("Resume") : qsTr("Pause")
                onClicked: root.watchProblem = root.control.setWatchPaused(modelData.path, !modelData.paused)
            }
            Button {
                objectName: "crowRemoveWatch"
                text: qsTr("Remove")
                onClicked: root.watchProblem = root.control.removeWatch(modelData.path)
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Stop keeping this folder's thumbnails ready (nothing is deleted)")
                ToolTip.delay: 600
            }
        }
    }

    CrowRow {
        label: qsTr("Watch a Folder")
        TextField {
            id: watchField
            objectName: "crowWatchField"
            Layout.preferredWidth: root.controlWidth
            // Starts with ~/ (owner, 2026-12-02): ~ is hard to find on some keyboards.
            text: "~/"
            onAccepted: addWatch.clicked()
        }
        Button {
            id: addWatch
            objectName: "crowAddWatch"
            text: qsTr("Add")
            enabled: watchField.text.trim() !== "" && watchField.text.trim() !== "~/"
            onClicked: {
                root.watchProblem = root.control.addWatch(watchField.text);
                if (root.watchProblem === "")
                    watchField.text = "~/";
            }
        }
    }
    Caption {
        visible: text !== ""
        color: Colors.error
        text: root.watchProblem
    }
    Caption {
        text: root.control ? qsTr("Saved in %1.").arg(root.control.locationsPath) : ""
    }

    // ---- the bar ---------------------------------------------------------------

    CrowRow {
        visible: root.control && root.control.barAvailable
        label: qsTr("Show on the Omarchy Bar")
        note: qsTr("A small widget with the thumbnail progress. Your bar settings are backed up first.")
        CrowSwitch {
            objectName: "crowBarSwitch"
            checked: root.control ? root.control.barWidget : false
            enabled: root.control && !root.control.barBusy
            onToggled: root.control.setBarWidget(checked)
        }
    }
    Caption {
        visible: text !== ""
        color: Colors.error
        text: root.control && root.control.problem !== "" && root.control.problem !== root.watchProblem
              ? root.control.problem : ""
    }

    // ---- network drives (phase 8) -------------------------------------------------

    Title {
        visible: root.drives !== null && root.drives.available
        text: qsTr("Network Drives")
    }

    CrowRow {
        visible: root.drives !== null && root.drives.available
        label: qsTr("Add Network Drive")
        note: qsTr("SMB, NFS, SFTP or WebDAV, kept for good: it connects by itself after a restart.")
        Button {
            objectName: "crowAddNetworkDrive"
            text: qsTr("Add…")
            onClicked: root.editorRequested("network-drive")
        }
    }

    Repeater {
        model: root.drives && root.drives.available ? root.drives.drives : []
        delegate: CrowRow {
            required property var modelData
            objectName: "crowNetworkDriveRow"
            label: modelData.name + (modelData.connected ? "" : qsTr(" (not connected now)"))
            note: modelData.source + "  →  " + modelData.mountPoint
            Button {
                objectName: "crowEditNetworkDriveButton"
                text: qsTr("Change…")
                enabled: !root.drives.busy
                onClicked: {
                    root.armedDrive = "";
                    root.drives.requestEdit(modelData.id);
                }
            }
            Button {
                objectName: "crowRemoveNetworkDriveButton"
                // Two clicks: the first asks, the second removes.
                text: root.armedDrive === modelData.id ? qsTr("Click Again to Remove") : qsTr("Remove…")
                enabled: !root.drives.busy
                onClicked: {
                    if (root.armedDrive !== modelData.id) {
                        root.armedDrive = modelData.id;
                        return;
                    }
                    root.armedDrive = "";
                    root.driveProblem = "";
                    root.drives.remove(modelData.id);
                }
            }
        }
    }

    Caption {
        visible: root.drives !== null && root.drives.available && root.drives.others.length > 0
        text: visible ? qsTr("Also in this computer's drive list, set up by hand (change those in /etc/fstab): %1")
                            .arg(root.drives.others.map(o => o.mountPoint).join(", ")) : ""
    }
    Caption {
        visible: text !== ""
        color: root.drives && root.drives.busy ? Colors.textDim : Colors.error
        text: root.drives && root.drives.busy ? qsTr("Working… (the admin password is asked for)") : root.driveProblem
    }
    Connections {
        target: root.drives
        function onFinished(action, ok, error, mountPoint, cancelled) {
            // Adding and changing show their problems in their own dialog.
            if (action === "remove")
                root.driveProblem = ok || cancelled ? "" : error;
        }
    }

    // ---- GitHub projects (phase 7) -------------------------------------------------

    Title { text: qsTr("GitHub Projects") }

    CrowRow {
        readonly property QtObject github: root.control ? root.control.github : null
        label: qsTr("Keep GitHub Projects in Folders")
        note: !github ? ""
            : !github.available ? qsTr("Needs the GitHub command-line tool (github-cli), signed in with “gh auth login”.")
            : qsTr("Your projects appear in %1, where you file them in folders. Moves show on GitHub as topics, "
                   + "and on a private GitHub-Index page. Right-click a folder there to download it.").arg(github.root)
        CrowSwitch {
            objectName: "crowGithubSwitch"
            checked: parent.parent.github ? parent.parent.github.enabled : false
            enabled: parent.parent.github !== null && parent.parent.github.available
            onToggled: parent.parent.github.setEnabled(checked)
        }
    }
    Caption {
        visible: text !== ""
        color: Colors.error
        text: root.control && root.control.github ? root.control.github.problem : ""
    }
}
