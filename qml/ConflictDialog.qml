import QtQuick
import QtQuick.Controls
import Omanta.Runtime

// Asked before an operation starts, once, for the whole set.
//
// "Keep both" is the default and the first button: it is the only choice that
// cannot lose data, and it should be the one a hurried Return keypress picks.
Dialog {
    id: root

    property var conflicting: []

    signal chosen(int policy)

    anchors.centerIn: Overlay.overlay
    margins: Sizes.px(8) // crow-files: a zoomed dialog never runs past the window's edges
    clip: true // crow-files: and nothing inside it runs past its own edges
    height: Sizes.fitValue(implicitHeight, Overlay.overlay ? Overlay.overlay.height : 0) // crow-files: fits the window
    width: Sizes.fit(460, Overlay.overlay ? Overlay.overlay.width : 0) // crow-files: fits the window
    modal: true
    closePolicy: Popup.CloseOnEscape

    function askAbout(names) {
        conflicting = names;
        open();
    }

    footer: DialogButtonBox {
        Button {
            text: qsTr("Keep both")
            DialogButtonBox.buttonRole: DialogButtonBox.AcceptRole
            onClicked: { root.chosen(FileOperations.RenameNew); root.close(); }
        }
        Button {
            text: qsTr("Skip")
            DialogButtonBox.buttonRole: DialogButtonBox.DestructiveRole
            onClicked: { root.chosen(FileOperations.Skip); root.close(); }
        }
        Button {
            text: qsTr("Replace")
            DialogButtonBox.buttonRole: DialogButtonBox.DestructiveRole
            onClicked: { root.chosen(FileOperations.Replace); root.close(); }
        }
    }

    Column {
        width: parent.width
        spacing: Sizes.px(8)

        Text {
            textFormat: Text.PlainText
            width: parent.width
            text: root.conflicting.length === 1
                  ? qsTr("“%1” already exists here.").arg(root.conflicting[0])
                  : qsTr("%1 items already exist here.").arg(root.conflicting.length)
            color: Colors.text
            font.pixelSize: Sizes.text(14)
            wrapMode: Text.WordWrap
        }

        Text {
            textFormat: Text.PlainText
            width: parent.width
            visible: root.conflicting.length > 1
            text: root.conflicting.slice(0, 6).join(", ")
                  + (root.conflicting.length > 6 ? "…" : "")
            color: Colors.textDim
            font.pixelSize: Sizes.text(12)
            wrapMode: Text.WordWrap
        }

        Text {
            textFormat: Text.PlainText
            width: parent.width
            text: qsTr("Replacing cannot be undone.")
            color: Colors.textDim
            font.pixelSize: Sizes.text(12)
        }
    }
}
