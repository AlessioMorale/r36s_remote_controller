import QtQuick
import RcUi
import RcBackend 1.0

// Screen layout option B, "Instrument Split" (design §3.2.1, recommended).
// Left: the WiFi-fed area (448x336 video + plots strip); right: the fixed ELRS
// instrument column. Only the left area changes between full and degraded mode.
//
// Layout contract (shared by any LayoutX.qml loaded by Main.qml):
//   property bool menuOpen         - set by Main
//   function handleMenuInput(btn)  - menu navigation (up/down/left/right/a/b)
//   function handleDriveInput(btn, pressed) - buttons with no driving role, while driving
//   function resetMenu()           - called when the menu opens
// Full-screen states (ELRS lost) and the status bar are drawn by Main.qml.
Item {
    id: layout
    property bool menuOpen: false
    property var otherLoudAlarms: []
    // The menu's "Pan and zoom the map": the menu is hidden and its buttons move the map
    // (D-pad pan, X/Y zoom, A reset); B goes back to the menu. Closing the menu ends it too.
    property bool mapControl: false
    onMenuOpenChanged: if (!menuOpen) mapControl = false

    function handleMenuInput(btn) {
        if (!mapControl) { menuOverlay.handle(btn); return }
        if (btn === "b" || (!videoArea.mapReady && btn === "a")) mapControl = false
        else videoArea.mapInput(btn)
    }
    function resetMenu() { mapControl = false; menuOverlay.reset() }

    // ---- while driving (drive_input): the D-pad and the free buttons act on the view ----------
    // AppConfig.viewKey cycles the views, mapModeKey switches the map's D-pad between pan and
    // zoom, mapResetKey puts the map back on the robot. A held D-pad repeats.
    property string dpadMode: "pan"     // "pan" or "zoom"
    property string heldDpad: ""
    readonly property var dpadNames: ["up", "down", "left", "right"]

    function handleDriveInput(btn, pressed) {
        if (dpadNames.indexOf(btn) >= 0) {
            if (!pressed) {
                if (heldDpad === btn) { heldDpad = ""; dpadRepeat.stop() }
                return
            }
            heldDpad = btn
            dpadStep(btn)
            dpadRepeat.interval = 400
            dpadRepeat.restart()
            return
        }
        if (!pressed) return
        if (btn === AppConfig.viewKey) cycleView()
        else if (btn === AppConfig.mapModeKey && videoArea.showMap) {
            dpadMode = dpadMode === "pan" ? "zoom" : "pan"
            flash(dpadMode === "pan" ? "D-pad pans the map" : "D-pad zooms the map")
        } else if (btn === AppConfig.mapResetKey && videoArea.showMap) {
            videoArea.mapInput("a")
            flash("Map reset")
        }
    }
    function dpadStep(btn) {
        if (menuOpen || !videoArea.showMap) return
        if (dpadMode === "pan") videoArea.mapInput(btn)
        else if (btn === "up") videoArea.mapInput("x")
        else if (btn === "down") videoArea.mapInput("y")
    }
    function cycleView() {
        const v = AppConfig.views
        if (v.length < 2) { flash("Only the video is available"); return }
        AppConfig.view = v[(v.indexOf(AppConfig.view) + 1) % v.length]
        flash(AppConfig.view === "map" ? "Map" : AppConfig.view === "video" ? "Video" : AppConfig.view)
    }
    Timer {
        id: dpadRepeat
        repeat: true
        onTriggered: {
            interval = 150
            if (layout.heldDpad !== "") layout.dpadStep(layout.heldDpad)
            else stop()
        }
    }

    property string flashText: ""
    function flash(text) { flashText = text; flashTimer.restart() }
    Timer { id: flashTimer; interval: 1500; onTriggered: layout.flashText = "" }

    VideoArea {
        id: videoArea
        x: 0; y: 0
        width: Theme.videoW
        height: parent.height
        videoH: Theme.videoH
    }

    InstrumentColumn {
        x: Theme.videoW + 2
        y: 0
        width: parent.width - x
        height: parent.height
    }

    MenuOverlay {
        id: menuOverlay
        x: 0; y: 0
        width: Theme.videoW
        height: parent.height
        visible: layout.menuOpen && !layout.mapControl
        onMapControlRequested: layout.mapControl = true
    }

    // Driving with the map shown: what the D-pad does; for a moment after a key, what it did.
    Rectangle {
        readonly property bool showMode: videoArea.mapReady
        visible: !layout.menuOpen && (layout.flashText !== "" || showMode)
        x: 6
        y: parent.height - height - 6
        width: hudText.implicitWidth + 16
        height: 26
        color: Theme.menuHeader
        border.color: Theme.border
        border.width: Theme.borderW
        Text {
            id: hudText
            anchors.centerIn: parent
            text: layout.flashText !== "" ? layout.flashText
                  : layout.dpadMode === "pan" ? "D-pad: pan"
                  : "D-pad: zoom ×" + videoArea.mapZoomLevel.toFixed(1)
            color: Theme.menuHeaderText
            font.family: Theme.mono
            font.pixelSize: 12
        }
    }

    MapControls {
        x: 0; y: 0
        width: Theme.videoW
        height: parent.height
        visible: layout.menuOpen && layout.mapControl
        ready: videoArea.mapReady
        zoomLevel: videoArea.mapZoomLevel
    }

    LoudBanner {
        x: 0; y: 0
        width: Theme.videoW
        alarms: layout.menuOpen && !layout.mapControl ? [] : layout.otherLoudAlarms
    }
}
