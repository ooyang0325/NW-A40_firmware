import QtQuick 2.2

Rectangle {
    id: button
    property string text
    property string detail
    property bool compact: false
    property bool selected: false
    property bool switchRow: false
    property bool chevron: false
    property bool backArrow: false
    property bool divider: true
    readonly property var sonyStyle: typeof viewstyle === "undefined" ? null : viewstyle
    readonly property string fontFamily: sonyStyle ? sonyStyle.font_family : ""
    signal clicked()

    implicitHeight: compact ? 54 : 84
    color: touch.pressed ? "#2a2a2e" : "transparent"
    Behavior on color { ColorAnimation { duration: touch.pressed ? 35 : 160; easing.type: Easing.OutQuad } }
    opacity: enabled ? 1 : 0.55
    Behavior on opacity { NumberAnimation { duration: 140; easing.type: Easing.OutQuad } }
    scale: compact && touch.pressed ? 0.96 : 1.0
    Behavior on scale { NumberAnimation { duration: touch.pressed ? 50 : 150; easing.type: Easing.OutCubic } }

    Accessible.role: switchRow ? Accessible.CheckBox : Accessible.Button
    Accessible.name: detail ? text + ", " + detail : text
    activeFocusOnTab: true
    Keys.onReturnPressed: clicked()
    Keys.onSpacePressed: clicked()

    Column {
        anchors {
            left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter
            leftMargin: button.compact ? 4 : 20
            rightMargin: button.switchRow ? 154 : button.chevron ? 52 : button.compact ? 4 : 20
        }
        spacing: 3
        Text {
            width: parent.width
            text: button.text
            textFormat: Text.PlainText
            elide: Text.ElideRight
            horizontalAlignment: button.compact ? Text.AlignHCenter : Text.AlignLeft
            color: button.selected && !button.switchRow ? "#90bec8" :
                   button.sonyStyle ? button.sonyStyle.textcolor.L1 : "#f2f2f2"
            font {
                family: button.fontFamily
                pixelSize: button.compact ? 18 : button.sonyStyle ? button.sonyStyle.textsize.L : 28
                weight: Font.Light
            }
        }
        Text {
            width: parent.width
            text: button.detail
            visible: text !== ""
            textFormat: Text.PlainText
            elide: Text.ElideRight
            color: button.sonyStyle ? button.sonyStyle.textcolor.L2 : "#a6a6a6"
            font {
                family: button.fontFamily
                pixelSize: button.sonyStyle ? button.sonyStyle.textsize.S : 20
                weight: Font.Light
            }
        }
    }

    Item {
        visible: button.switchRow
        width: 144
        height: parent.height
        anchors { right: parent.right; rightMargin: 20 }
        Text {
            anchors.verticalCenter: parent.verticalCenter
            text: button.selected ? "ON" : "OFF"
            color: button.selected ? "#f2f2f2" : "#a6a6a6"
            font { family: button.fontFamily; pixelSize: 19 }
        }
        Image {
            id: track
            anchors { right: parent.right; verticalCenter: parent.verticalCenter }
            width: 84; height: 84
            source: !button.switchRow ? "" : !button.enabled ? "qrc:/switch_default_background_disable.png" :
                    button.selected ? "qrc:/switch_default_background_on.png" : "qrc:/switch_default_background_off.png"
            Image {
                anchors.verticalCenter: parent.verticalCenter
                x: button.selected ? parent.width - width : 0
                width: 40; height: 40
                source: !button.switchRow ? "" : !button.enabled ? "qrc:/switch_default_thumb_disable.png" :
                        button.selected ? "qrc:/switch_default_thumb_on.png" : "qrc:/switch_default_thumb_off.png"
                Behavior on x { NumberAnimation { duration: 190; easing.type: Easing.OutBack; easing.overshoot: 0.85 } }
            }
        }
    }

    Item {
        visible: button.chevron || button.backArrow
        width: 12; height: 12
        anchors.verticalCenter: parent.verticalCenter
        x: button.backArrow ? (parent.width - width) / 2 : parent.width - width - 24
        rotation: button.backArrow ? 225 : 45
        Rectangle { width: 2; height: parent.height; anchors.right: parent.right; color: "#aaa" }
        Rectangle { width: parent.width; height: 2; color: "#aaa" }
    }

    Rectangle {
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
        height: 1
        visible: button.divider && !button.backArrow
        color: button.activeFocus || (button.compact && button.selected) ? "#90bec8" : "#333333"
    }

    MouseArea {
        id: touch
        anchors.fill: parent
        onClicked: button.clicked()
    }
}
