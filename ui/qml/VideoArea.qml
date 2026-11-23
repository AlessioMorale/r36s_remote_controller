import QtQuick
import RcUi
import RcBackend 1.0

// The network-fed part of the screen (WiFi or Ethernet) (design §3.2.1 option B): video on top
// (videoH) and the plots strip below. video.source picks the video: "webrtc"
// (native view, WebrtcView, the robot's webrtcsink stream; no plots) or
// "lichtblick" (below). With the robot's bridge reachable it
// hosts Lichtblick (one view whose fixed layout holds both the video panel and
// the plot). Otherwise, or while Lichtblick is (re)starting, native placeholders
// are shown. Watchdog (plan T4.5): on failure the view is destroyed and
// recreated after an exponential backoff (2 s, 4 s, ... 30 s).
//
// AppConfig.view "map" (menu, View) shows the Lichtblick map page (lichtblick/layout_map.json) over
// the whole area instead, whatever video.source is; the WebRTC stream is stopped meanwhile.
Item {
    id: area
    property int videoH: Theme.videoH

    readonly property bool showMap: AppConfig.view === "map"
    readonly property bool useWebrtc: !showMap && AppConfig.videoSource === "webrtc" && Webrtc.available
    readonly property bool wantedRtc: useWebrtc && Net.robotReachable
    readonly property bool canHost: AppConfig.mapAvailable && (showMap || AppConfig.videoSource === "lichtblick")
    readonly property bool wanted: canHost && Net.robotReachable
    property bool cooling: false        // waiting out the backoff after a failure
    property int failures: 0
    property string lastFailure: ""
    property int backoffMs: 2000
    readonly property bool viewReady: lbLoader.item !== null && lbLoader.item.ready === true
    readonly property bool mapReady: showMap && viewReady
    readonly property real mapZoomLevel: mapReady ? lbLoader.item.zoomLevel : 1

    // Pan / zoom / reset the map (LayoutB, while the menu's map mode is on).
    function mapInput(button) { return mapReady ? lbLoader.item.mapInput(button) : false }

    onWantedRtcChanged: syncWebrtc()
    // WiFi client <-> access point moves the robot to another address (AppConfig.robotHost).
    Connections {
        target: AppConfig
        function onRobotHostChanged() { area.syncWebrtc() }
        // Also the video <-> map switch: the same view loads the other page.
        function onLichtblickUrlChanged() { if (lbLoader.item) lbLoader.item.url = AppConfig.lichtblickUrl }
    }
    Component.onCompleted: syncWebrtc()
    function syncWebrtc() {
        if (wantedRtc)
            Webrtc.start(AppConfig.signallerUri, AppConfig.webrtcStunServer,
                         AppConfig.webrtcStallMs, AppConfig.webrtcConnectTimeoutMs)
        else
            Webrtc.stop()
    }

    function headline() {
        if (useWebrtc && wantedRtc) {
            if (Webrtc.state === "retrying") return "Video restarting"
            return "Connecting video…"
        }
        const what = showMap ? "map" : "video"
        return wanted ? (cooling ? (showMap ? "Map" : "Video") + " view restarting" : "Connecting " + what + "…")
                      : "No " + what + " link"
    }
    function detail() {
        if (useWebrtc && wantedRtc)
            return Webrtc.state === "retrying" ? "retry in " + Math.round(Webrtc.retryInMs / 1000) + " s" : "waiting for the robot's stream"
        return wanted ? (cooling ? "retry in " + Math.round(backoffMs / 1000) + " s" : "loading Lichtblick") : "line-of-sight only"
    }
    function reasonText() {
        if (showMap && !AppConfig.lichtblickEnabled) return "Lichtblick disabled in config"
        if (!showMap && AppConfig.videoSource === "none") return "video disabled in config"
        if (AppConfig.videoSource === "webrtc" && !Webrtc.available) return "WebRTC not available in this build"
        if (!showMap && !AppConfig.lichtblickEnabled && !useWebrtc) return "Lichtblick disabled in config"
        if (!AppConfig.webEngineAvailable) return "built without QtWebEngine"
        if (Net.link === "down") return "no network (WiFi or Ethernet)"
        if (Net.vpn === "down" && !AppConfig.apActive) return "VPN down"
        if (!Net.robotReachable) return "robot bridge " + Net.robotEndpoint + " unreachable"
        return ""
    }

    // --- native placeholders (always underneath) ---------------------------
    Placeholder {
        id: videoPh
        x: 0; y: 0
        width: area.width
        height: area.showMap ? area.height : area.videoH
        headline: area.headline()
        detail: area.detail()
        reason: area.wantedRtc ? (Webrtc.state === "retrying" ? Webrtc.reason : Net.robotEndpoint)
                               : area.wanted ? (area.cooling ? area.lastFailure : Net.robotEndpoint) : area.reasonText()
    }
    Placeholder {
        visible: !area.showMap
        x: 0
        y: area.videoH + 2
        width: area.width
        height: area.height - area.videoH - 2
        headline: area.useWebrtc ? "Video only" : "Plots need network"
        headlineSize: 18
        detail: ""
    }

    // --- native WebRTC video --------------------------------------------------
    Loader {
        x: 0; y: 0
        width: area.width
        height: area.videoH
        active: area.useWebrtc
        source: area.useWebrtc ? "WebrtcView.qml" : ""
        visible: Webrtc.state === "live"
    }

    // --- Lichtblick --------------------------------------------------------
    Loader {
        id: lbLoader
        anchors.fill: parent
        active: area.wanted && !area.cooling
        visible: area.viewReady
        asynchronous: false
        source: area.canHost ? "LichtblickWeb.qml" : ""
        onLoaded: {
            item.url = AppConfig.lichtblickUrl
            item.loadTimeoutMs = AppConfig.lichtblickLoadTimeoutMs
            item.pingIntervalMs = AppConfig.lichtblickPingIntervalMs
            item.hangTimeoutMs = AppConfig.lichtblickHangTimeoutMs
        }
    }
    Connections {
        target: lbLoader.item
        ignoreUnknownSignals: true
        function onFailed(reason) {
            area.failures += 1
            area.lastFailure = reason
            area.backoffMs = Math.min(30000, 2000 * Math.pow(2, Math.min(area.failures - 1, 4)))
            // Unload outside the view's own signal handler: destroys the WebEngineView.
            Qt.callLater(function() { area.cooling = true; backoff.restart() })
        }
    }
    Timer {
        id: backoff
        interval: area.backoffMs
        onTriggered: area.cooling = false
    }
    // A view that stays healthy for a minute resets the backoff.
    Timer {
        interval: 60000
        running: area.viewReady
        onTriggered: { area.failures = 0; area.backoffMs = 2000 }
    }
}
