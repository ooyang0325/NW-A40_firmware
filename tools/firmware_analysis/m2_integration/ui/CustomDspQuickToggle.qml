import QtQuick 2.3

DspButton {
    id: quick
    readonly property bool bypassed: config.isOn("bypass", false)
    text: !config.ready ? "DSP?" : bypassed ? "BYP" : "DSP"
    textSize: 16
    selected: config.ready && !bypassed
    enabled: config.ready
    Accessible.name: !config.ready ? "Custom DSP unavailable" :
                     bypassed ? "Custom DSP bypassed; tap to activate" :
                                "Custom DSP active; tap to bypass"
    onClicked: config.toggle("bypass", false)

    DspConfig { id: config; polling: quick.visible }
}
