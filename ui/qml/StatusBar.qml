import QtQuick
import RcUi
import RcBackend 1.0

// Always-on status bar, drawn natively above everything (design §3.2).
// Left: what is missing or overridden (daemon, gamepad, active overrides, design §6).
// Right: handheld battery, the handheld's IP address (WiFi or Ethernet, always shown) and the
// network/VPN indicator (quiet severity: never red).
// The input mode, turbo and switch positions are in the Drive tile (ArmTile).
//
// Every element has a fixed width, sized for its longest usual text, so nothing moves when a
// number changes; a longer text (e.g. "robot unreachable") shrinks to fit its box instead.
// Violet fill, so every text on it is Paper (5.7:1).
Rectangle {
    id: bar
    color: Theme.bar

    readonly property var inp: Telemetry.input
    readonly property var ovr: Telemetry.overrides
    readonly property int fs: Theme.fsBar - 1

    // Width of `sample` in the bar's font: the fixed size of a field.
    component Measure: TextMetrics {
        font.family: Theme.mono
        font.pixelSize: bar.fs
        font.weight: Font.DemiBold
    }
    Measure { id: mBattery; text: "R36S 100% charging" }
    Measure { id: mAddress; text: "255.255.255.255" }
    Measure { id: mNet; text: "WiFi direct 999 ms" }

    // Text in a box of fixed width: left-aligned, shrunk (not elided) when it does not fit.
    component Field: Text {
        anchors.verticalCenter: parent ? parent.verticalCenter : undefined
        color: Theme.barText
        font.family: Theme.mono
        font.pixelSize: bar.fs
        fontSizeMode: Text.HorizontalFit
        minimumPixelSize: 9
        horizontalAlignment: Text.AlignLeft
        verticalAlignment: Text.AlignVCenter
        height: bar.height
    }

    component Chip: Rectangle {
        property alias text: label.text
        property color fg: Theme.barText
        property color fill: "transparent"
        property bool strong: false
        height: bar.height - 8
        radius: 0
        color: fill
        border.color: Theme.paper
        border.width: 1
        Text {
            id: label
            anchors { fill: parent; leftMargin: 7; rightMargin: 7 }
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            color: parent.fg
            font.family: Theme.mono
            font.pixelSize: bar.fs
            font.weight: parent.strong ? Font.DemiBold : Font.Normal
            fontSizeMode: Text.HorizontalFit
            minimumPixelSize: 9
        }
    }

    Row {
        id: left
        anchors { left: parent.left; leftMargin: 4; verticalCenter: parent.verticalCenter }
        spacing: 4

        Chip {
            visible: !Ipc.connected
            width: 96
            text: "No daemon"
            fill: Theme.crit; fg: Theme.critText; strong: true
        }
        Chip {
            visible: Ipc.connected && bar.inp.device === false
            width: 110
            text: "Pad missing"
            fill: Theme.crit; fg: Theme.critText; strong: true
        }
        Chip {
            visible: bar.ovr.length > 0
            width: 150
            text: "Override " + Fmt.overridesText(bar.ovr)
            fill: Theme.armedFill; fg: Theme.armedText; strong: true
        }
    }

    Row {
        anchors { right: parent.right; rightMargin: 8; verticalCenter: parent.verticalCenter }
        spacing: 12
        height: bar.height

        Field {
            width: Math.ceil(mBattery.advanceWidth)
            text: Host.percent >= 0 ? "R36S " + Host.percent + "%" + (Host.charging ? " charging" : Host.percent <= 15 ? " low" : "") : ""
            font.weight: Host.percent >= 0 && Host.percent <= 15 ? Font.DemiBold : Font.Normal
        }
        Field {
            width: Math.ceil(mAddress.advanceWidth)
            text: Net.address !== "" ? Net.address : Net.link === "down" ? "no IP" : ""
        }
        Row {
            spacing: 6
            height: bar.height
            Rectangle {
                anchors.verticalCenter: parent.verticalCenter
                width: 10; height: 10; radius: 0
                color: Net.degraded ? "transparent" : Theme.paper
                border.color: Theme.paper
                border.width: 2
            }
            Field {
                width: Math.ceil(mNet.advanceWidth)
                text: Net.summary
                font.weight: Net.degraded ? Font.Normal : Font.DemiBold
            }
        }
    }
}
