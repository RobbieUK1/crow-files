import QtQuick
import Omanta.Runtime

// crow-files: laid over a whole window (spec: "Sizing and zoom").
//   - Ctrl + scroll changes the zoom anywhere in the window.
//   - The zoom level shows briefly in the middle when it changes.
//   - A mistake in ~/.config/crow-files/settings.toml shows along the bottom
//     (the last good settings stay in use).
// Takes no clicks: everything underneath works as before.
Item {
    id: overlay
    anchors.fill: parent
    z: 1000

    readonly property QtObject appearance: Sizes.appearance

    WheelHandler {
        acceptedModifiers: Qt.ControlModifier
        acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
        property real pending: 0
        onWheel: event => {
            if (!overlay.appearance)
                return;
            // One notch is 120; touchpads send many small steps.
            pending += event.angleDelta.y;
            while (pending >= 120) {
                overlay.appearance.zoomIn();
                pending -= 120;
            }
            while (pending <= -120) {
                overlay.appearance.zoomOut();
                pending += 120;
            }
            event.accepted = true;
        }
    }

    Rectangle {
        id: badge
        objectName: "crowZoomBadge"
        anchors.centerIn: parent
        width: badgeText.implicitWidth + Sizes.px(36)
        height: badgeText.implicitHeight + Sizes.px(20)
        radius: Colors.radius * 2
        color: Qt.alpha(Colors.chrome, 0.95)
        border.color: Colors.border
        border.width: Sizes.line
        opacity: 0
        visible: opacity > 0

        Text {
            id: badgeText
            textFormat: Text.PlainText
            anchors.centerIn: parent
            text: Sizes.zoomPercent + "%"
            color: Colors.text
            font.pixelSize: Sizes.text(28)
            font.bold: true
        }

        Behavior on opacity { NumberAnimation { duration: 150 } }
    }

    Timer {
        id: badgeTimer
        interval: 900
        onTriggered: badge.opacity = 0
    }

    Connections {
        target: overlay.appearance
        function onZoomChanged() {
            badge.opacity = 1;
            badgeTimer.restart();
        }
    }

    Rectangle {
        objectName: "crowSettingsProblem"
        visible: text !== "" // settings.toml, menus.toml or sidebar.toml
        readonly property string text: overlay.appearance && overlay.appearance.problem !== ""
                                       ? overlay.appearance.problem
                                       : Platform.crowMenus && Platform.crowMenus.problem !== ""
                                         ? Platform.crowMenus.problem
                                       : Platform.crowSidebar && Platform.crowSidebar.problem !== ""
                                         ? Platform.crowSidebar.problem : ""
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: Sizes.px(8)
        height: problemText.implicitHeight + Sizes.px(12)
        radius: Colors.radius
        color: Qt.alpha(Colors.chrome, 0.97)
        border.color: Colors.error
        border.width: Sizes.line

        Text {
            id: problemText
            textFormat: Text.PlainText
            anchors.verticalCenter: parent.verticalCenter
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.margins: Sizes.px(10)
            wrapMode: Text.Wrap
            color: Colors.text
            font.pixelSize: Sizes.text(12)
            text: parent.text !== ""
                  ? qsTr("Crow Files couldn't use %1 — keeping the last good settings.").arg(parent.text)
                  : ""
        }
    }
}
