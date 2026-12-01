pragma Singleton

import QtQuick
import Omanta.Runtime

// crow-files: the size tokens (spec: "Sizing and zoom"). Every size in the
// interface — text, icons, padding, row heights, dialog widths — is written
// as one of these, so one zoom level (Ctrl +/−, Ctrl + scroll, 50%–300%)
// scales every window together and live.
//
//   Sizes.text(13)   a font size designed at 13 px
//   Sizes.px(8)      a length designed at 8 px (never below 1 when n ≥ 1)
//   Sizes.body       the normal interface text (the system font's size)
//
// The numbers passed in are the sizes at 100%, kept from omanta's design.
QtObject {
    readonly property QtObject appearance: Platform.crowAppearance
    readonly property real zoom: appearance ? appearance.zoom : 1
    readonly property int zoomPercent: appearance ? appearance.zoomPercent : 100

    // The sidebar's width (dragged by its edge), scaled by the zoom.
    readonly property int sidebarWidth: px(appearance ? appearance.sidebarWidth : 200)

    // The system interface font, in px at 100%.
    readonly property int baseBody: Qt.application.font.pixelSize > 0
                                    ? Qt.application.font.pixelSize
                                    : Math.round(Qt.application.font.pointSize * 4 / 3)
    readonly property int body: text(baseBody)

    function text(n) {
        return Math.max(6, Math.round(n * zoom));
    }

    function px(n) {
        if (n === 0)
            return 0;
        const v = Math.round(n * zoom);
        return n > 0 ? Math.max(1, v) : Math.min(-1, v);
    }

    // A dialog's size: its designed size, but never bigger than the room it
    // has (the window's overlay width or height), less a small gap.
    function fit(n, room) {
        return room > 0 ? Math.min(px(n), room - px(16)) : px(n);
    }
    function fitValue(value, room) {
        return room > 0 ? Math.min(value, room - px(16)) : value;
    }

    // A border or hairline: 1 px up to 150%, then thicker.
    readonly property int line: Math.max(1, Math.round(zoom - 0.25))
}
