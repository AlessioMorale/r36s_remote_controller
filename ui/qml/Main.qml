import QtQuick
import RcUi
import QtQuick.Window
import RcBackend 1.0

// Root window: 640x480, fullscreen on the device (eglfs).
// Z order: layout < ELRS-lost screen < status bar (always on top, design §3.2).
Window {
    id: win
    width: Theme.screenW
    height: Theme.screenH
    minimumWidth: Theme.screenW
    minimumHeight: Theme.screenH
    maximumWidth: Theme.screenW
    maximumHeight: Theme.screenH
    visible: true
    visibility: AppConfig.fullscreen ? Window.FullScreen : Window.Windowed
    color: Theme.bg
    title: "Slamming Works remote controller"

    readonly property bool menuOpen: Telemetry.menuMode && Ipc.connected
    readonly property var otherLoud: Alarms.loudAlarms.filter(a => a.id !== "elrs_lost")
    readonly property bool elrsLostScreen: Alarms.elrsLost && !menuOpen
    readonly property int contentH: Theme.screenH - Theme.statusBarH

    onMenuOpenChanged: if (menuOpen && layoutLoader.item) layoutLoader.item.resetMenu()

    Item {
        id: root
        anchors.fill: parent
        focus: true

        // Desktop testing only: the device has no keyboard; the daemon sends menu_input and
        // drive_input. While driving: arrows = D-pad, Space = start, F = fn, B = b.
        // PageUp / PageDown = the side volume buttons, in every mode.
        function driveKey(event, pressed) {
            if (win.menuOpen || !layoutLoader.item || event.isAutoRepeat) return
            const map = {}
            map[Qt.Key_Up] = "up"; map[Qt.Key_Down] = "down"; map[Qt.Key_Left] = "left"; map[Qt.Key_Right] = "right"
            map[Qt.Key_Space] = "start"; map[Qt.Key_F] = "fn"; map[Qt.Key_B] = "b"; map[Qt.Key_A] = "a"
            const btn = map[event.key]
            if (btn) {
                layoutLoader.item.handleDriveInput(btn, pressed)
                event.accepted = true
            }
        }
        Keys.onReleased: function(event) { driveKey(event, false) }
        Keys.onPressed: function(event) {
            if (event.key === Qt.Key_PageUp || event.key === Qt.Key_PageDown) {
                win.volumeButton(event.key === Qt.Key_PageUp ? "up" : "down", event.isAutoRepeat)
                event.accepted = true
                return
            }
            if (!win.menuOpen) { driveKey(event, true); return }
            if (!layoutLoader.item) return
            const map = {}
            map[Qt.Key_Up] = "up"; map[Qt.Key_Down] = "down"
            map[Qt.Key_Left] = "left"; map[Qt.Key_Right] = "right"
            map[Qt.Key_Return] = "a"; map[Qt.Key_Enter] = "a"; map[Qt.Key_A] = "a"
            map[Qt.Key_Escape] = "b"; map[Qt.Key_Backspace] = "b"; map[Qt.Key_B] = "b"
            map[Qt.Key_X] = "x"; map[Qt.Key_Y] = "y"
            const btn = map[event.key]
            if (btn) {
                layoutLoader.item.handleMenuInput(btn)
                event.accepted = true
            }
        }

        // Swappable screen layout (T0.7): LayoutB.qml today; A/C would be siblings.
        Loader {
            id: layoutLoader
            x: 0; y: 0
            width: parent.width
            height: win.contentH
            source: "Layout" + (AppConfig.layout || "B") + ".qml"
            onStatusChanged: if (status === Loader.Error) source = "LayoutB.qml"
            onLoaded: {
                item.menuOpen = Qt.binding(() => win.menuOpen)
                item.otherLoudAlarms = Qt.binding(() => win.otherLoud)
            }
        }

        ElrsLostScreen {
            x: 0; y: 0
            width: parent.width
            height: win.contentH
            visible: win.elrsLostScreen
            toneOn: Tone.active
            toneMuted: win.toneMuted
        }

        // Volume and mute feedback, over everything but the status bar.
        Rectangle {
            id: osd
            function show(text) { osdText.text = text; visible = true; osdTimer.restart() }
            visible: false
            z: 90
            anchors.horizontalCenter: parent.horizontalCenter
            y: win.contentH - height - 12
            width: osdText.implicitWidth + 24
            height: 34
            color: Theme.menuHeader
            border.color: Theme.border
            border.width: Theme.borderW
            Text {
                id: osdText
                anchors.centerIn: parent
                color: Theme.menuHeaderText
                font.family: Theme.font
                font.pixelSize: Theme.fsMed
                font.weight: Font.DemiBold
            }
            Timer { id: osdTimer; interval: 1500; onTriggered: osd.visible = false }
        }

        StatusBar {
            x: 0
            y: win.contentH
            width: parent.width
            height: Theme.statusBarH
            z: 100
        }
    }

    Connections {
        target: Ipc
        function onMenuInput(button) {
            if (win.menuOpen && layoutLoader.item) layoutLoader.item.handleMenuInput(button)
        }
        function onDriveInput(button, pressed) {
            // Releases always go through, so a held D-pad never keeps repeating.
            if (layoutLoader.item && (!win.menuOpen || !pressed)) layoutLoader.item.handleDriveInput(button, pressed)
        }
    }

    // ---- the loud-alarm tone (AlarmTone: GStreamer to ALSA on the handheld) ------------------
    // Only a connection that was up and went down sounds, not one that is not up yet at start:
    //  * `quiet`: loud alarms already active while the daemon connection is being (re)made (the
    //    first second after it connects; the daemon replays its active alarms on connect). They
    //    stay silent until they clear once: ELRS lost at start, with the link never up, is silent.
    //  * ui_daemon_lost is quiet until the daemon has been connected once.
    // The banners and the ELRS-lost screen still show; only the tone waits.
    // A side volume button pressed while the tone sounds mutes it for the alarms sounding then
    // (`silenced`). A new loud alarm sounds again; an alarm that clears is forgotten, so it sounds
    // again if it comes back. Otherwise the buttons set the tone's volume.
    property bool daemonLive: false     // connected for at least daemonLiveTimer.interval
    property bool daemonEverLive: false
    Timer {
        id: daemonLiveTimer
        interval: 1000
        running: Ipc.connected && !win.daemonLive
        onTriggered: { win.daemonLive = true; win.daemonEverLive = true; win.updateQuiet() }
    }
    Connections {
        target: Ipc
        function onConnectedChanged() { if (!Ipc.connected) win.daemonLive = false; win.updateQuiet() }
    }
    property var quiet: []
    readonly property var loudIds: Alarms.loudAlarms.map(a => a.id)
    function updateQuiet() {
        const startup = loudIds.filter(id => id === "ui_daemon_lost" ? !daemonEverLive : !daemonLive)
        const kept = quiet.filter(id => loudIds.indexOf(id) >= 0)
        quiet = kept.concat(startup.filter(id => kept.indexOf(id) < 0))
    }
    readonly property var soundIds: loudIds.filter(id => quiet.indexOf(id) < 0)
    property var silenced: []
    readonly property bool toneMuted: soundIds.length > 0 && soundIds.every(id => silenced.indexOf(id) >= 0)
    onLoudIdsChanged: {
        updateQuiet()
        silenced = silenced.filter(id => loudIds.indexOf(id) >= 0)
    }
    Binding {
        target: Tone
        property: "active"
        value: AppConfig.soundEnabled && win.soundIds.length > 0 && !win.toneMuted
    }
    Binding { target: Tone; property: "muted"; value: win.toneMuted }
    Connections {
        target: VolumeKeys
        function onPressed(button, repeat) { win.volumeButton(button, repeat) }
    }
    function volumeButton(button, repeat) {
        if (Tone.active) {
            if (!repeat) { win.silenced = win.soundIds.slice(); osd.show("Alarm tone muted") }
            return
        }
        if (!AppConfig.soundAvailable) return
        Tone.stepVolume(button === "up" ? 1 : -1)
        osd.show("Alarm volume " + Math.round(Tone.volume * 100) + "%")
        if (AppConfig.soundEnabled && !repeat) Tone.test(300)   // hear the new level
    }
}
