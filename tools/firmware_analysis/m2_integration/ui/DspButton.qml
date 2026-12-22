import QtQuick 2.3

Rectangle {
    id: button
    property alias text: caption.text
    property bool selected: false
    property int textSize: 22
    signal clicked()

    implicitHeight: 60
    implicitWidth: 96
    radius: 3
    color: touch.pressed ? "#314640" : selected ? "#20342e" : "#1b1b1b"
    border.color: activeFocus || selected ? "#87d9c4" : "#393939"
    opacity: enabled ? 1 : 0.6

    Accessible.role: Accessible.Button
    Accessible.name: text
    activeFocusOnTab: true
    Keys.onReturnPressed: clicked()
    Keys.onSpacePressed: clicked()

    Text {
        id: caption
        anchors.fill: parent
        anchors.leftMargin: 8
        anchors.rightMargin: 8
        verticalAlignment: Text.AlignVCenter
        horizontalAlignment: Text.AlignHCenter
        elide: Text.ElideRight
        textFormat: Text.PlainText
        font.pixelSize: button.textSize
        color: button.selected ? "#a6f1dc" : "#f2f2f2"
    }

    MouseArea {
        id: touch
        anchors.fill: parent
        onClicked: button.clicked()
    }
}
