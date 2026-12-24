import QtQuick 2.2

Item {
    id: quick
    readonly property bool bypassed: config.isOn("bypass", false)
    enabled: config.ready
    Accessible.role: Accessible.Button
    Accessible.name: !config.ready ? "Custom DSP unavailable" :
                     bypassed ? "Custom DSP bypassed; tap to activate" :
                                "Custom DSP active; tap to bypass"
    activeFocusOnTab: true
    Keys.onReturnPressed: config.toggle("bypass", false)
    Keys.onSpacePressed: config.toggle("bypass", false)

    Text {
        anchors.centerIn: parent
        text: quick.bypassed ? "BYP" : "DSP"
        color: !config.ready ? "#777777" : touch.pressed || quick.activeFocus ? "#ffffff" :
               quick.bypassed ? "#999999" : "#e4e4e4"
        font { pixelSize: 14; weight: Font.DemiBold }
        scale: touch.pressed ? 0.90 : 1.0
        Behavior on scale { NumberAnimation { duration: touch.pressed ? 45 : 140; easing.type: Easing.OutCubic } }
    }
    MouseArea {
        id: touch
        anchors.fill: parent
        onClicked: config.toggle("bypass", false)
    }
    DspConfig { id: config; polling: quick.visible; pollInterval: 2500 }
}
