import QtQuick
import QtQuick.Controls
import Omanta.Runtime

// crow-files: the sidebar's right edge, dragged to make it wider or
// narrower. The width is remembered (settings.toml, sidebar_width) at 100%
// zoom, so zooming still scales it; double-click puts back the usual width.
Item {
    id: resizer
    objectName: "sidebarResizer"

    required property Item sidebar
    property bool active: true

    anchors.top: sidebar.top
    anchors.bottom: sidebar.bottom
    x: sidebar.x + sidebar.width - width / 2
    width: Sizes.px(8)
    z: sidebar.z + 1
    visible: active && sidebar.visible

    readonly property bool dragging: mouse.pressed

    Rectangle {
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: Math.max(2, Sizes.line * 2)
        color: Colors.accent
        opacity: mouse.pressed ? 0.9 : mouse.containsMouse ? 0.5 : 0
        Behavior on opacity { NumberAnimation { duration: 120 } }
    }

    MouseArea {
        id: mouse
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.SplitHCursor
        preventStealing: true

        property real startX: 0
        property real startWidth: 0

        onPressed: event => {
            startX = mapToItem(null, event.x, 0).x;
            startWidth = resizer.sidebar.width;
        }
        onPositionChanged: event => {
            if (!pressed || !Sizes.appearance)
                return;
            const wanted = startWidth + mapToItem(null, event.x, 0).x - startX;
            Sizes.appearance.sidebarWidth = Math.round(wanted / Sizes.zoom);
        }
        onDoubleClicked: {
            if (Sizes.appearance)
                Sizes.appearance.sidebarWidth = Sizes.appearance.defaultSidebarWidth;
        }
    }

    ToolTip.visible: mouse.containsMouse && !mouse.pressed
    ToolTip.delay: 800
    ToolTip.text: qsTr("Drag to resize the sidebar · double-click for the usual width")
}
