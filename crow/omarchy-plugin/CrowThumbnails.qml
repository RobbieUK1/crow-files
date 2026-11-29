// crow-files: Omarchy bar widget for crow-thumbd (spec: "Top bar module").
// Reads `crow-thumbd --watch-json` (one JSON status line per change).
//   icon: idle / working / paused / warning (a location offline, alert colour)
//   left click: pause or resume background thumbnails
//   right click: menu (scan now, pause/resume, open Crow Files, settings)
// Status text comes from our own service but is still treated as data:
// shown only as plain text, and long names are cut short.
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import Quickshell
import Quickshell.Io
import qs.Commons as Commons
import qs.Ui as Ui

Ui.BarIconButton {
    id: root

    property var status: ({ state: "stopped" })
    readonly property string serviceState: String(status.state || "stopped")
    readonly property string settingsPath: Quickshell.env("HOME") + "/.config/crow-files/locations.toml"

    Commons.Translations { id: strings; directory: Qt.resolvedUrl("i18n") }

    // Nerd Font glyphs: image, sync, pause, warning.
    text: serviceState === "paused" ? ""
        : serviceState === "warning" ? ""
        : serviceState === "working" ? ""
        : ""
    active: serviceState === "warning" || panelState.open
    dimmed: serviceState === "stopped"
    tooltipText: describe()

    onPressed: function(button) {
        if (button === Qt.LeftButton) {
            if (serviceState !== "stopped")
                run([serviceState === "paused" ? "--resume" : "--pause"])
        } else if (button === Qt.RightButton || button === Qt.MiddleButton) {
            if (panelState.open)
                panelState.hide()
            else
                panelState.show()
        }
    }

    // The menu calls these on its owner when it closes itself (a click
    // elsewhere, another bar menu opening). Without them it would switch
    // itself off directly, cutting its link to panelState, and later right
    // clicks would do nothing.
    function open() { panelState.show() }
    function close() { panelState.hide() }
    function closeForPopoutSwitch() { panelState.hide() }

    function run(args) {
        Quickshell.execDetached(["crow-thumbd"].concat(args))
    }

    function short(text, max) {
        const s = String(text || "")
        return s.length > max ? s.slice(0, max - 1) + "…" : s
    }

    function baseName(path) {
        const s = String(path || "")
        return s.slice(s.lastIndexOf("/") + 1)
    }

    function count(n) {
        return Commons.I18n.formatNumber(Number(n) || 0, 0)
    }

    function describe() {
        const lines = [strings.t("title") + " — " + strings.t("state." + serviceState)]
        if (serviceState === "stopped") {
            lines.push(strings.t("stopped.hint"))
            return lines.join("\n")
        }
        const queued = Number(status.queued) || 0
        if (queued > 0)
            lines.push(strings.tn("waiting", queued).arg(count(queued)))
        const made = Number((status.session || {}).made) || 0
        if (made > 0)
            lines.push(strings.tn("made", made).arg(count(made)))
        const locations = Array.isArray(status.locations) ? status.locations.slice(0, 10) : []
        for (const l of locations)
            if (l && l.offline)
                lines.push(strings.t("offline.line").arg(short(baseName(l.root), 60)).arg(short(l.reason, 80)))
        const watches = Array.isArray(status.watches) ? status.watches.slice(0, 12) : []
        for (const w of watches) {
            if (!w)
                continue
            const what = w.offline ? strings.t("watch.offline")
                : w.paused ? strings.t("watch.paused")
                : w.scanning ? strings.t("watch.scanning")
                : strings.tn("watch.files", Number(w.files) || 0).arg(count(w.files))
            lines.push("• " + strings.t("watch.line").arg(short(baseName(w.path), 60)).arg(what))
        }
        if (status.config_error)
            lines.push(strings.t("settings.problem").arg(short(status.config_error, 120)))
        lines.push(strings.t("hint"))
        return lines.join("\n")
    }

    Process {
        id: watcher
        command: ["crow-thumbd", "--watch-json"]
        running: true
        stdout: SplitParser {
            onRead: line => {
                if (line.length > 65536)
                    return
                try {
                    const parsed = JSON.parse(line)
                    if (parsed && typeof parsed === "object")
                        root.status = parsed
                } catch (error) {
                }
            }
        }
        onExited: {
            root.status = { state: "stopped" }
            restart.start()
        }
    }

    // If crow-thumbd isn't installed or the watcher dies, try again later.
    Timer {
        id: restart
        interval: 10000
        onTriggered: watcher.running = true
    }

    Ui.PanelController { id: panelState }

    Ui.KeyboardPanel {
        id: panel
        owner: root
        anchorItem: root
        bar: root.bar
        open: panelState.open
        contentWidth: fittedContentWidth(Commons.Style.space(340))
        contentHeight: fittedContentHeight(layout.implicitHeight)
        focusTarget: layout

        ColumnLayout {
            id: layout
            anchors.fill: parent
            spacing: Commons.Style.space(4)
            Keys.onEscapePressed: panelState.hide()

            Text {
                Layout.fillWidth: true
                textFormat: Text.PlainText
                text: strings.t("title") + " — " + strings.t("state." + root.serviceState)
                color: Commons.Color.popups.text
                font.pixelSize: Commons.Style.font.title
                font.bold: true
                elide: Text.ElideRight
            }

            Ui.Button {
                Layout.fillWidth: true
                leftAlign: true
                focusable: true
                enabled: root.serviceState !== "stopped" && root.serviceState !== "paused"
                text: strings.t("menu.scan")
                onClicked: { root.run(["--scan-now"]); panelState.hide() }
            }
            Ui.Button {
                Layout.fillWidth: true
                leftAlign: true
                focusable: true
                enabled: root.serviceState !== "stopped"
                text: root.serviceState === "paused" ? strings.t("menu.resume") : strings.t("menu.pause")
                onClicked: { root.run([root.serviceState === "paused" ? "--resume" : "--pause"]); panelState.hide() }
            }
            Ui.Button {
                Layout.fillWidth: true
                leftAlign: true
                focusable: true
                text: strings.t("menu.open")
                onClicked: { Quickshell.execDetached(["omanta", "--new-window"]); panelState.hide() }
            }
            Ui.Button {
                Layout.fillWidth: true
                leftAlign: true
                focusable: true
                text: strings.t("menu.settings")
                onClicked: {
                    Quickshell.execDetached(["omarchy", "launch", "config", "editor", root.settingsPath])
                    panelState.hide()
                }
            }
        }
    }
}
