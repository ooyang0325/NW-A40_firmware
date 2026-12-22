import QtQuick 2.3

Rectangle {
    id: entry
    width: 480
    height: 72
    property bool opened: false
    color: touch.pressed ? "#262626" : "#151515"

    Accessible.role: Accessible.Button
    Accessible.name: "Custom DSP"
    activeFocusOnTab: true
    Keys.onReturnPressed: opened = true
    onVisibleChanged: if (!visible) opened = false

    Text {
        anchors.verticalCenter: parent.verticalCenter
        anchors.left: parent.left
        anchors.leftMargin: 20
        color: "#f2f2f2"
        font.pixelSize: 25
        text: "Custom DSP"
    }
    Rectangle {
        width: 11; height: 11
        anchors.right: parent.right
        anchors.rightMargin: 25
        anchors.verticalCenter: parent.verticalCenter
        rotation: 45
        color: "transparent"
        Rectangle { width: 2; height: parent.height; anchors.right: parent.right; color: "#a4a4a4" }
        Rectangle { width: parent.width; height: 2; color: "#a4a4a4" }
    }
    Rectangle {
        height: 1
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
        color: "#343434"
    }
    MouseArea { id: touch; anchors.fill: parent; onClicked: entry.opened = true }

    function overlayParent() {
        var item = entry
        while (item.parent)
            item = item.parent
        return item
    }

    Loader {
        parent: entry.overlayParent()
        anchors.fill: parent
        z: 10000
        active: entry.opened
        sourceComponent: CustomDspPanel { onClosed: entry.opened = false }
    }
}
