import QtQuick
import RcUi

// Shown over the map while the menu's "Pan and zoom the map" mode is on (LayoutB). The menu
// mode is still active in the daemon, so the robot is not driven: the header says so, like the
// menu's. The footer lists the buttons and the zoom relative to the layout.
Item {
    id: bar
    property bool ready: false
    property real zoomLevel: 1

    Rectangle {
        anchors { left: parent.left; right: parent.right; top: parent.top }
        height: 32
        color: Theme.menuHeader
        border.color: Theme.border
        border.width: Theme.borderW
        Text {
            anchors { left: parent.left; leftMargin: 8; right: parent.right; rightMargin: 8; verticalCenter: parent.verticalCenter }
            elide: Text.ElideRight
            text: "Map: sticks held neutral, robot not driven"
            color: Theme.menuHeaderText
            font.family: Theme.font
            font.pixelSize: 14
            font.weight: Font.DemiBold
        }
    }

    Rectangle {
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
        height: 28
        color: Theme.bg
        border.color: Theme.border
        border.width: Theme.borderW
        Text {
            anchors.centerIn: parent
            text: bar.ready ? "D-pad pan · X/Y zoom ×" + bar.zoomLevel.toFixed(1) + " · A reset · B back"
                            : "Map not loaded · B back"
            color: Theme.textDim
            font.family: Theme.mono
            font.pixelSize: 12
        }
    }
}
