import QtQuick
import RcUi
import QtWebEngine

// The Lichtblick page (design §3.3, plan T4.5). Only compiled in with
// RC_UI_WEBENGINE. It runs in Chromium's renderer process; the host (VideoArea)
// destroys and recreates this item when `failed` is emitted.
//
// Failure detection:
//  * renderProcessTerminated (crash, OOM kill, kill -9 of the renderer)
//  * the main frame fails to load, or does not finish within loadTimeoutMs
//  * hang: a trivial runJavaScript() round trip gets no answer for hangTimeoutMs
//
// Map camera (map.html, a top-down 3D panel): the handheld has no pointer, so mapInput() drives the
// panel's three.js OrbitControls with the events they already listen to on the 3D canvas: W/A/S/D
// keydowns pan (Lichtblick sets them as the pan keys; with Alt held it pans in screen space) and
// wheel events zoom. Each key pans keyPanPx pixels and each wheel event scales the view by 0.95,
// so the page's camera offset is tracked here and "reset" sends the inverse.
Item {
    id: root
    property url url
    property int loadTimeoutMs: 30000
    property int pingIntervalMs: 3000
    property int hangTimeoutMs: 10000

    property bool ready: false
    property bool dead: false
    property double lastPong: 0

    signal failed(string reason)

    // Map camera, relative to the layout's: zoom in wheel steps (+ = in), pan in key presses
    // counted at zoom 0 (OrbitControls pans by keyPanPx screen pixels, so the distance a press
    // moves on the ground scales with the zoom).
    readonly property int keyPanPx: 7
    readonly property int panPresses: 8         // per D-pad press: 56 px, an eighth of the view
    readonly property int zoomWheels: 4         // per button press: x0.81
    readonly property int zoomMin: -32          // ~5x the layout's distance
    readonly property int zoomMax: 40           // ~1/8 of it
    property int mapZoom: 0
    property real mapPanX: 0
    property real mapPanY: 0

    onUrlChanged: {
        // A new page (video <-> map, or another robot address): wait for its load again.
        ready = false
        mapZoom = 0; mapPanX = 0; mapPanY = 0
    }

    function zoomFactor(z) { return Math.pow(0.95, z) }

    // Sends `keysX` right (+) / left (-) and `keysY` up (+) / down (-) pan presses and `wheels`
    // zoom steps (+ in) to the 3D canvas. The canvas is the one with tabIndex 1000 (set by the
    // panel's CameraStateSettings so it receives keys).
    function sendCamera(keysX, keysY, wheels) {
        const js = "(function(px,py,w){" +
            "const c=document.querySelector('canvas[tabindex=\"1000\"]');if(!c)return false;" +
            "const key=function(code,n){for(let i=0;i<n;i++)c.dispatchEvent(new KeyboardEvent('keydown',{code:code,altKey:true}));" +
            "c.dispatchEvent(new KeyboardEvent('keyup',{code:code}));};" +
            "if(px>0)key('KeyD',px);if(px<0)key('KeyA',-px);if(py>0)key('KeyW',py);if(py<0)key('KeyS',-py);" +
            "const r=c.getBoundingClientRect();" +
            "for(let i=0;i<Math.abs(w);i++)c.dispatchEvent(new WheelEvent('wheel',{deltaY:w>0?-100:100,cancelable:true," +
            "clientX:r.left+r.width/2,clientY:r.top+r.height/2}));" +
            "return true;})(" + keysX + "," + keysY + "," + wheels + ")"
        view.runJavaScript(js, function(ok) { if (ok !== true) console.warn("map camera: no 3D canvas in the page") })
    }

    function pan(dx, dy) {
        sendCamera(dx * panPresses, dy * panPresses, 0)
        const f = zoomFactor(mapZoom)
        mapPanX += dx * panPresses * f
        mapPanY += dy * panPresses * f
    }
    function zoom(dir) {
        const next = Math.max(zoomMin, Math.min(zoomMax, mapZoom + dir * zoomWheels))
        if (next === mapZoom) return
        sendCamera(0, 0, next - mapZoom)
        mapZoom = next
    }
    function resetCamera() {
        const f = zoomFactor(mapZoom)
        sendCamera(-Math.round(mapPanX / f), -Math.round(mapPanY / f), -mapZoom)
        mapPanX = 0; mapPanY = 0; mapZoom = 0
    }

    // Menu buttons while the map is being moved (LayoutB). Returns false for buttons it ignores.
    function mapInput(button) {
        if (!ready) return false
        switch (button) {
        case "up": pan(0, 1); return true
        case "down": pan(0, -1); return true
        case "left": pan(-1, 0); return true
        case "right": pan(1, 0); return true
        case "x": zoom(1); return true
        case "y": zoom(-1); return true
        case "a": resetCamera(); return true
        }
        return false
    }
    // Zoom relative to the layout, for the hint bar (1.0 = as baked).
    readonly property real zoomLevel: 1 / zoomFactor(mapZoom)

    function fail(reason) {
        if (dead) return
        dead = true
        ready = false
        console.warn("Lichtblick view failed:", reason)
        failed(reason)
    }

    WebEngineProfile {
        id: profile
        // Nothing persisted: every start loads the layout baked into index.html.
        offTheRecord: true
        httpCacheType: WebEngineProfile.MemoryHttpCache
        persistentCookiesPolicy: WebEngineProfile.NoPersistentCookies
    }

    WebEngineView {
        id: view
        anchors.fill: parent
        profile: profile
        url: root.url
        backgroundColor: Theme.novid
        activeFocusOnPress: false
        settings.localContentCanAccessRemoteUrls: true   // file:// page -> ws://robot:8765
        settings.localContentCanAccessFileUrls: true
        settings.showScrollBars: false
        settings.errorPageEnabled: false
        settings.playbackRequiresUserGesture: false
        settings.focusOnNavigationEnabled: false

        onLoadingChanged: function(info) {
            if (info.status === WebEngineView.LoadSucceededStatus) {
                root.lastPong = Date.now()
                root.ready = true
            } else if (info.status === WebEngineView.LoadFailedStatus) {
                root.fail("load failed: " + info.errorString)
            }
        }
        onRenderProcessTerminated: function(status, exitCode) {
            root.fail("renderer terminated (status " + status + ", code " + exitCode + ")")
        }
    }

    Timer {
        interval: root.loadTimeoutMs
        running: !root.ready && !root.dead
        onTriggered: root.fail("load timeout")
    }

    Timer {
        interval: root.pingIntervalMs
        repeat: true
        running: root.ready && !root.dead
        onTriggered: {
            if (Date.now() - root.lastPong > root.hangTimeoutMs) {
                root.fail("renderer hung (no JS reply for " + (Date.now() - root.lastPong) + " ms)")
                return
            }
            view.runJavaScript("1", function(result) { root.lastPong = Date.now() })
        }
    }
}
