import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Omanta.Runtime

// crow-files: Add Network Drive (phase 8 step 2), and the same dialog to
// change one (askEdit): same folder, an empty password keeps the saved one. A permanent drive: SMB,
// NFS, SFTP or WebDAV, added to /etc/fstab by crow-netdrive with the admin
// password, so it's there after every restart and for every program (Plex
// included). The sign-in is checked before the password is asked for, and a
// drive that doesn't connect isn't added. Nothing here waits on the network:
// crow-netdrive runs in its own process and answers with a signal.
Dialog {
    id: root
    objectName: "crowNetworkDriveDialog"

    readonly property QtObject drives: Platform.crowControl ? Platform.crowControl.networkDrives : null
    readonly property var kinds: ["smb", "nfs", "sftp", "webdav"]
    readonly property string kind: kinds[kindBox.currentIndex]
    property bool nameEdited: false
    property bool findingShares: false
    property string problem: ""
    property string shareProblem: ""
    // The drive being changed ("" when adding one).
    property string editId: ""
    readonly property bool editing: editId !== ""

    // The new drive's folder, to open it.
    signal added(string mountPoint)
    // A drive was changed.
    signal saved(string mountPoint)

    anchors.centerIn: Overlay.overlay
    margins: Sizes.px(8)
    clip: true
    height: Sizes.fitValue(implicitHeight, Overlay.overlay ? Overlay.overlay.height : 0)
    width: Sizes.fit(500, Overlay.overlay ? Overlay.overlay.width : 0)
    modal: true
    closePolicy: root.drives && root.drives.busy ? Popup.NoAutoClose : Popup.CloseOnEscape
    title: editing ? qsTr("Change Network Drive") : qsTr("Add Network Drive")

    function ask() {
        clear();
        editId = "";
        kindBox.currentIndex = 0;
        if (root.drives)
            root.drives.refresh();
        open();
        serverField.forceActiveFocus();
    }

    // Opens the dialog filled in with drive `id`, to change it.
    function askEdit(id) {
        const listed = root.drives ? root.drives.drives.find(d => d.id === id) : undefined;
        if (!listed)
            return;
        const d = listed.drive || {};
        clear();
        editId = id;
        kindBox.currentIndex = Math.max(0, kinds.indexOf(d.kind || listed.kind));
        serverField.text = d.server || "";
        if (kind === "smb") {
            shareField.model = d.path ? [d.path] : [];
            shareField.editText = d.path || "";
        } else {
            folderField.text = d.path || "";
        }
        userField.text = d.user || "";
        domainField.text = d.domain || "";
        portField.text = d.port > 0 ? String(d.port) : "";
        nameField.text = listed.name;
        nameEdited = true;
        const key = keyBox.find(d.identityFile || "");
        if (key >= 0)
            keyBox.currentIndex = key;
        open();
        serverField.forceActiveFocus();
    }

    function clear() {
        for (const field of [serverField, folderField, userField, passwordField, domainField, portField, nameField])
            field.text = "";
        shareField.model = [];
        shareField.editText = "";
        nameEdited = false;
        problem = "";
        shareProblem = "";
    }

    // What the name box suggests until it's typed in: the share or folder's
    // last part, or the server.
    function suggestedName() {
        let base = "";
        if (kind === "smb")
            base = shareField.editText.trim();
        else if (kind === "nfs" || kind === "sftp")
            base = folderField.text.trim().replace(/\/+$/, "").split("/").pop();
        else
            base = serverField.text.trim().replace(/^https?:\/\//, "").replace(/\/+$/, "").split("/").pop();
        if (base === "")
            base = serverField.text.trim().replace(/^https?:\/\//, "").split(/[/.:]/)[0];
        return base === "" ? "" : base.charAt(0).toUpperCase() + base.slice(1);
    }
    function refreshName() {
        if (!nameEdited)
            nameField.text = suggestedName();
    }

    readonly property bool complete: {
        if (serverField.text.trim() === "" || nameField.text.trim() === "")
            return false;
        if (kind === "smb")
            return shareField.editText.trim() !== "" && userField.text.trim() !== "";
        if (kind === "nfs")
            return folderField.text.trim().startsWith("/");
        if (kind === "sftp")
            return userField.text.trim() !== "" && keyBox.currentText !== "";
        return userField.text.trim() !== "";
    }

    function submit() {
        if (!complete || !root.drives || root.drives.busy)
            return;
        problem = "";
        const drive = {
            kind: kind,
            name: nameField.text.trim(),
            server: serverField.text.trim(),
            path: kind === "smb" ? shareField.editText.trim() : folderField.text.trim(),
            user: kind === "nfs" ? "" : userField.text.trim(),
            domain: kind === "smb" ? domainField.text.trim() : "",
            port: kind === "sftp" && portField.text !== "" ? parseInt(portField.text) : 0,
            identityFile: kind === "sftp" ? keyBox.currentText : ""
        };
        const password = kind === "smb" || kind === "webdav" ? passwordField.text : "";
        if (editing)
            root.drives.edit(editId, drive, password);
        else
            root.drives.add(drive, password);
    }

    Connections {
        target: root.drives
        function onSharesFound(shares, error) {
            root.findingShares = false;
            root.shareProblem = error;
            const current = shareField.editText;
            shareField.model = shares;
            shareField.editText = current !== "" ? current : (shares.length > 0 ? shares[0] : "");
            if (error === "" && shares.length === 0)
                root.shareProblem = qsTr("The server didn't list any shares; type the share's name.");
            root.refreshName();
        }
        function onFinished(action, ok, error, mountPoint, cancelled) {
            if (action !== (root.editing ? "edit" : "add") || !root.visible)
                return;
            if (ok) {
                passwordField.text = "";
                root.close();
                if (root.editing)
                    root.saved(mountPoint);
                else
                    root.added(mountPoint);
            } else {
                root.problem = error;
            }
        }
    }

    // A label beside each box: a filled box no longer shows its hint.
    component FieldLabel: Text {
        textFormat: Text.PlainText
        Layout.alignment: Qt.AlignRight | Qt.AlignVCenter
        horizontalAlignment: Text.AlignRight
        color: Colors.text
        font.pixelSize: Sizes.text(13)
    }
    component Hint: Text {
        textFormat: Text.PlainText
        Layout.fillWidth: true
        color: Colors.textDim
        font.pixelSize: Sizes.text(12)
        wrapMode: Text.WordWrap
    }

    ColumnLayout {
        width: parent.width
        spacing: Sizes.px(10)
        enabled: !(root.drives && root.drives.busy)

        Text {
            textFormat: Text.PlainText
            Layout.fillWidth: true
            text: root.editing
                  ? qsTr("The drive keeps its folder, so anything that uses it (Plex, say) keeps working. "
                         + "If it doesn't connect after the change, it's left as it was.")
                  : qsTr("The drive is added for good: it connects by itself when opened, after every restart, "
                         + "and other programs (Plex, say) see it too. Your admin password is asked for once.")
            color: Colors.textDim
            font.pixelSize: Sizes.text(12)
            wrapMode: Text.WordWrap
        }

        GridLayout {
            Layout.fillWidth: true
            columns: 2
            columnSpacing: Sizes.px(10)
            rowSpacing: Sizes.px(6)

            FieldLabel { text: qsTr("Type") }
            ComboBox {
                id: kindBox
                objectName: "crowNetdriveKind"
                Layout.fillWidth: true
                enabled: !root.editing
                model: [qsTr("SMB (Windows, most NAS boxes)"), qsTr("NFS (Linux, NAS)"),
                        qsTr("SFTP (any computer with SSH)"), qsTr("WebDAV (Nextcloud and other web storage)")]
                onCurrentIndexChanged: { root.problem = ""; root.refreshName(); }
            }

            FieldLabel { text: root.kind === "webdav" ? qsTr("Address") : qsTr("Server") }
            TextField {
                id: serverField
                objectName: "crowNetdriveServer"
                Layout.fillWidth: true
                placeholderText: root.kind === "webdav" ? qsTr("https://cloud.example.com/remote.php/dav/files/me/")
                                                        : qsTr("nas.local or 192.168.1.20")
                color: Colors.text
                selectByMouse: true
                onTextChanged: root.refreshName()
            }

            // SMB: the share, typed or picked from what the server lists.
            FieldLabel { visible: root.kind === "smb"; text: qsTr("Share") }
            RowLayout {
                visible: root.kind === "smb"
                Layout.fillWidth: true
                spacing: Sizes.px(6)
                ComboBox {
                    id: shareField
                    objectName: "crowNetdriveShare"
                    Layout.fillWidth: true
                    editable: true
                    model: []
                    onEditTextChanged: root.refreshName()
                }
                Button {
                    objectName: "crowNetdriveFindShares"
                    text: root.findingShares ? qsTr("Looking…") : qsTr("Find Shares")
                    enabled: !root.findingShares && serverField.text.trim() !== ""
                    onClicked: {
                        root.findingShares = true;
                        root.shareProblem = "";
                        root.drives.findShares(serverField.text, userField.text, passwordField.text);
                    }
                }
            }
            Item { visible: root.kind === "smb"; implicitWidth: 1; implicitHeight: 1 }
            Hint {
                visible: root.kind === "smb"
                text: root.shareProblem !== "" ? root.shareProblem
                                               : qsTr("Type the share's name, or fill in the user name and password and press Find Shares.")
            }

            FieldLabel { visible: root.kind === "nfs" || root.kind === "sftp"; text: qsTr("Folder") }
            TextField {
                id: folderField
                objectName: "crowNetdriveFolder"
                visible: root.kind === "nfs" || root.kind === "sftp"
                Layout.fillWidth: true
                placeholderText: root.kind === "nfs" ? qsTr("/volume1/media") : qsTr("empty: your home folder there")
                color: Colors.text
                selectByMouse: true
                onTextChanged: root.refreshName()
            }

            FieldLabel { visible: root.kind !== "nfs"; text: qsTr("User name") }
            RowLayout {
                visible: root.kind !== "nfs"
                Layout.fillWidth: true
                spacing: Sizes.px(6)
                TextField {
                    id: userField
                    objectName: "crowNetdriveUser"
                    Layout.fillWidth: true
                    placeholderText: root.kind === "smb" ? qsTr("guest for none") : ""
                    color: Colors.text
                    selectByMouse: true
                }
                Text {
                    textFormat: Text.PlainText
                    visible: root.kind === "sftp"
                    text: qsTr("Port")
                    color: Colors.text
                    font.pixelSize: Sizes.text(13)
                }
                TextField {
                    id: portField
                    visible: root.kind === "sftp"
                    Layout.preferredWidth: Sizes.px(80)
                    placeholderText: "22"
                    validator: IntValidator { bottom: 1; top: 65535 }
                    color: Colors.text
                    selectByMouse: true
                }
            }

            FieldLabel { visible: passwordField.visible; text: qsTr("Password") }
            TextField {
                id: passwordField
                objectName: "crowNetdrivePassword"
                visible: root.kind === "smb" || root.kind === "webdav"
                Layout.fillWidth: true
                placeholderText: root.editing ? qsTr("leave empty to keep the saved password") : ""
                echoMode: TextInput.Password
                color: Colors.text
                selectByMouse: true
                onAccepted: root.submit()
            }

            FieldLabel { visible: root.kind === "smb"; text: qsTr("Domain") }
            TextField {
                id: domainField
                visible: root.kind === "smb"
                Layout.fillWidth: true
                placeholderText: qsTr("usually leave empty")
                color: Colors.text
                selectByMouse: true
            }

            // SFTP signs in with an SSH key, never a password kept on disk.
            FieldLabel { visible: root.kind === "sftp"; text: qsTr("SSH key") }
            ComboBox {
                id: keyBox
                visible: root.kind === "sftp"
                Layout.fillWidth: true
                model: root.drives ? root.drives.sshKeys : []
            }
            Item { visible: root.kind === "sftp"; implicitWidth: 1; implicitHeight: 1 }
            Hint {
                visible: root.kind === "sftp"
                text: keyBox.count === 0
                      ? qsTr("You have no SSH key yet. Make one in a terminal with “ssh-keygen”, copy it to the "
                             + "server with “ssh-copy-id user@server”, then come back.")
                      : qsTr("Connect once in a terminal first (ssh user@server), so this computer knows the server.")
            }

            FieldLabel { text: qsTr("Name") }
            TextField {
                id: nameField
                objectName: "crowNetdriveName"
                Layout.fillWidth: true
                placeholderText: qsTr("shown in the sidebar")
                color: Colors.text
                selectByMouse: true
                maximumLength: 60
                onTextEdited: root.nameEdited = text !== ""
            }
        }

        Text {
            textFormat: Text.PlainText
            objectName: "crowNetdriveStatus"
            Layout.fillWidth: true
            visible: text !== ""
            text: root.drives && root.drives.busy ? qsTr("Connecting… (the admin password is asked for once the sign-in is checked)")
                                                  : root.problem
            color: root.drives && root.drives.busy ? Colors.textDim : Colors.error
            font.pixelSize: Sizes.text(12)
            wrapMode: Text.WordWrap
        }
    }

    footer: DialogButtonBox {
        Button {
            text: qsTr("Cancel")
            enabled: !(root.drives && root.drives.busy)
            DialogButtonBox.buttonRole: DialogButtonBox.RejectRole
        }
        Button {
            objectName: "crowNetdriveAdd"
            text: root.editing ? qsTr("Save") : qsTr("Add")
            enabled: root.complete && root.drives !== null && !root.drives.busy
            DialogButtonBox.buttonRole: DialogButtonBox.ActionRole
            onClicked: root.submit()
        }
    }

    onClosed: passwordField.text = ""
}
