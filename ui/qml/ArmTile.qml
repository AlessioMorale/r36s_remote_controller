import QtQuick
import RcUi
import RcBackend 1.0

// Arm / deadman state as decided by the daemon (design §6). Display only:
// arming is possible only with the physical L1+R1 gesture.
// Also the driving inputs that used to be in the status bar: the input mode in the title
// (Drive / Menu), turbo and the cycle switches (mapping.toml, e.g. the robot mode) as chips at
// the top right, and momentary switches while held (e.g. Home) on the last line.
Tile {
    id: armTile
    readonly property var a: Telemetry.arm
    readonly property bool hasData: Fmt.has(a.state)
    readonly property bool menu: Telemetry.menuMode
    readonly property var inp: Telemetry.input
    readonly property var switches: Ipc.connected && inp.switches ? inp.switches : []
    readonly property var heldLabels: switches.filter(s => s.kind === "momentary" && s.label !== "").map(s => s.label)

    title: menu ? "Menu" : "Drive"
    value: !hasData ? Fmt.none
         : a.state === "armed" ? "Armed"
         : a.state === "arming" ? "Arming…"
         : "Disarmed"
    sub1: !hasData ? ""
        : menu ? "Menu open, sticks neutral"
        : a.state === "armed" ? (a.deadman ? "R1 held" : "R1 released")
        : a.state === "arming" ? "keep L1+R1 held"
        : "Hold L1+R1 1 s to arm"
    sub2: hasData ? heldLabels.concat(["AUX1 " + (a.aux1 ? "high" : "low")]).join(" · ") : ""
    stale: hasData && !Telemetry.fresh
    tileState: !hasData ? "nodata" : (a.state === "armed" || a.state === "arming") ? "armed" : "normal"

    component MiniChip: Rectangle {
        property alias text: chipText.text
        property bool filled: false
        height: 16
        width: chipText.implicitWidth + 8
        radius: 0
        color: filled ? armTile.fg : "transparent"
        border.color: armTile.fg
        border.width: 1
        Text {
            id: chipText
            anchors.centerIn: parent
            color: parent.filled ? armTile.color : armTile.fg
            font.family: Theme.mono
            font.pixelSize: 11
            font.weight: parent.filled ? Font.DemiBold : Font.Normal
        }
    }
    // Hidden while the badge (Stale / No data) takes that corner: the values would be old.
    Row {
        anchors { right: parent.right; top: parent.top; margins: 6 }
        visible: armTile.badge === "" && Ipc.connected
        spacing: 3
        MiniChip {
            visible: Fmt.has(armTile.inp.turbo)
            text: "Turbo"
            filled: armTile.inp.turbo === true
        }
        // A forced (failsafe) position is outlined, a selected one filled.
        Repeater {
            model: armTile.switches.filter(s => s.kind !== "momentary" && s.label !== "")
            MiniChip {
                required property var modelData
                text: modelData.label
                filled: !modelData.forced
            }
        }
    }

    // ARMING blinks so the 1 s hold is visible.
    property bool blinkPhase: false
    opacity: blinkPhase ? 0.55 : 1.0
    Timer {
        interval: 300
        repeat: true
        running: Telemetry.arm.state === "arming"
        onTriggered: armTile.blinkPhase = !armTile.blinkPhase
        onRunningChanged: if (!running) armTile.blinkPhase = false
    }
}
