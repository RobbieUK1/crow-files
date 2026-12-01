import QtQuick
import QtQuick.Controls
import Omanta.Runtime

// For the actions that cannot be taken back.
Dialog {
    id: root

    property string message: ""
    property string detail: ""
    property string confirmText: "Delete"

    signal confirmed()

    anchors.centerIn: Overlay.overlay
    margins: Sizes.px(8) // crow-files: a zoomed dialog never runs past the window's edges
    clip: true // crow-files: and nothing inside it runs past its own edges
    height: Sizes.fitValue(implicitHeight, Overlay.overlay ? Overlay.overlay.height : 0) // crow-files: fits the window
    width: Sizes.fit(440, Overlay.overlay ? Overlay.overlay.width : 0) // crow-files: fits the window
    modal: true
    closePolicy: Popup.CloseOnEscape

    footer: DialogButtonBox {
        Button {
            text: qsTr("Cancel")
            DialogButtonBox.buttonRole: DialogButtonBox.RejectRole
        }
        Button {
            text: root.confirmText
            DialogButtonBox.buttonRole: DialogButtonBox.AcceptRole
        }
    }

    Column {
        width: parent.width
        spacing: Sizes.px(8)

        Text {
            textFormat: Text.PlainText
            width: parent.width
            text: root.message
            color: Colors.text
            font.pixelSize: Sizes.text(14)
            wrapMode: Text.WordWrap
        }

        Text {
            textFormat: Text.PlainText
            width: parent.width
            visible: root.detail !== ""
            text: root.detail
            color: Colors.textDim
            font.pixelSize: Sizes.text(12)
            wrapMode: Text.WordWrap
        }
    }

    onAccepted: root.confirmed()
}
