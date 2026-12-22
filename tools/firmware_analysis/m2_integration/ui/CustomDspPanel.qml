import QtQuick 2.3

FocusScope {
    id: panel
    width: 480
    height: 800
    signal closed()
    property bool choosingPreset: false
    readonly property string preset: config.value("preset", "none") || "none"
    readonly property real balance: Number(config.value("balance", "0")) || 0
    readonly property real preamp: Number(config.value("manual_preamp", "0")) || 0

    function goBack() {
        if (choosingPreset)
            choosingPreset = false
        else if (!config.busy)
            closed()
    }

    function step(key, current, amount, low, high) {
        var target = Math.round((current + amount) * 2) / 2
        config.update(key, Math.max(low, Math.min(high, target)).toFixed(1))
    }

    function db(value) { return (value > 0 ? "+" : "") + value.toFixed(1) + " dB" }

    function selectPreset(name) {
        config.update("preset", name)
        choosingPreset = false
    }

    Component.onCompleted: forceActiveFocus()
    Keys.onPressed: {
        if (event.key === Qt.Key_Back || event.key === Qt.Key_Escape) {
            goBack()
            event.accepted = true
        }
    }
    onChoosingPresetChanged: if (choosingPreset) config.refreshPresets()

    DspConfig { id: config }
    Timer {
        interval: 2000
        running: panel.choosingPreset
        repeat: true
        onTriggered: config.refreshPresets()
    }

    Rectangle { anchors.fill: parent; color: "#0f0f0f" }
    MouseArea { anchors.fill: parent; onWheel: wheel.accepted = true }

    Rectangle {
        id: header
        width: parent.width
        height: 76
        color: "#161616"
        Text {
            anchors { left: parent.left; leftMargin: 20; verticalCenter: parent.verticalCenter }
            text: panel.choosingPreset ? "AutoEQ presets" : "Custom DSP"
            color: "#f5f5f5"
            font.pixelSize: 29
        }
        DspButton {
            anchors { right: parent.right; rightMargin: 14; verticalCenter: parent.verticalCenter }
            width: 90; height: 56
            text: panel.choosingPreset ? "Back" : "Close"
            enabled: panel.choosingPreset || !config.busy
            onClicked: panel.goBack()
        }
        Rectangle {
            anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
            height: 1; color: "#363636"
        }
    }

    Text {
        id: notice
        anchors { left: parent.left; right: parent.right; top: header.bottom; margins: 16 }
        text: config.error || (config.ready ? "" : "DSP settings unavailable. Check the DSP folder.")
        visible: text.length > 0
        height: visible ? implicitHeight : 0
        color: "#ffd1a0"
        font.pixelSize: 17
        wrapMode: Text.WordWrap
    }

    Flickable {
        id: settings
        anchors { left: parent.left; right: parent.right; top: notice.bottom; bottom: parent.bottom; topMargin: 12 }
        visible: !panel.choosingPreset
        contentHeight: controls.height + 24
        clip: true
        boundsBehavior: Flickable.StopAtBounds

        Column {
            id: controls
            x: 16
            width: settings.width - 32
            spacing: 9

            DspButton {
                width: parent.width
                enabled: config.ready
                selected: !config.isOn("bypass", false) && config.ready
                text: "Master bypass: " + (selected ? "ACTIVE" : "BYPASSED")
                onClicked: config.toggle("bypass", false)
            }

            DspButton {
                width: parent.width
                enabled: config.ready
                selected: config.isOn("eq", true) && config.ready
                text: "Parametric EQ: " + (selected ? "ON" : "OFF")
                onClicked: config.toggle("eq", true)
            }

            DspButton {
                width: parent.width
                enabled: config.ready
                text: "Preset: " + (panel.preset.toLowerCase() === "none" ? "Inline INI" : panel.preset)
                onClicked: panel.choosingPreset = true
            }

            Text { text: "Crossfeed"; color: "#ddd"; font.pixelSize: 21 }
            Row {
                width: parent.width
                spacing: 6
                Repeater {
                    model: [{ "key": "off", "label": "Off" }, { "key": "default", "label": "Default" },
                            { "key": "chu_moy", "label": "Chu Moy" }, { "key": "jan_meier", "label": "Jan Meier" }]
                    DspButton {
                        width: (controls.width - 18) / 4
                        enabled: config.ready
                        textSize: 19
                        text: modelData.label
                        selected: config.value("crossfeed", "off").toLowerCase().replace(/^chu$/, "chu_moy")
                                        .replace(/^jan$/, "jan_meier") === modelData.key
                        Accessible.name: "Crossfeed: " + text
                        onClicked: config.update("crossfeed", modelData.key)
                    }
                }
            }

            Text { text: "ReplayGain"; color: "#ddd"; font.pixelSize: 21 }
            Row {
                width: parent.width
                spacing: 6
                Repeater {
                    model: ["Off", "Track", "Album"]
                    DspButton {
                        width: (controls.width - 12) / 3
                        enabled: config.ready
                        text: modelData
                        selected: config.value("replaygain", "track").toLowerCase() === modelData.toLowerCase()
                        Accessible.name: "ReplayGain: " + text
                        onClicked: config.update("replaygain", modelData.toLowerCase())
                    }
                }
            }

            Text {
                text: "L/R balance  ·  " + (panel.balance < 0 ? "L " : panel.balance > 0 ? "R " : "") +
                      panel.db(Math.abs(panel.balance)).replace("+", "")
                color: "#ddd"; font.pixelSize: 21
            }
            Row {
                width: parent.width
                spacing: 6
                DspButton {
                    width: (controls.width - 12) / 3; text: "− 0.5"
                    enabled: config.ready && panel.balance > -12
                    Accessible.name: "Shift balance left by 0.5 dB"
                    onClicked: panel.step("balance", panel.balance, -0.5, -12, 12)
                }
                DspButton {
                    width: (controls.width - 12) / 3; text: "0"
                    enabled: config.ready
                    Accessible.name: "Center balance"
                    onClicked: config.update("balance", "0.0")
                }
                DspButton {
                    width: (controls.width - 12) / 3; text: "+ 0.5"
                    enabled: config.ready && panel.balance < 12
                    Accessible.name: "Shift balance right by 0.5 dB"
                    onClicked: panel.step("balance", panel.balance, 0.5, -12, 12)
                }
            }

            Row {
                width: parent.width
                spacing: 6
                DspButton {
                    width: (controls.width - 6) / 2
                    enabled: config.ready
                    selected: config.isOn("auto_preamp", true)
                    text: "Auto-preamp: " + (selected ? "ON" : "OFF")
                    onClicked: config.toggle("auto_preamp", true)
                }
                DspButton {
                    width: (controls.width - 6) / 2
                    enabled: config.ready
                    selected: config.isOn("limiter", true)
                    text: "Limiter: " + (selected ? "ON" : "OFF")
                    onClicked: config.toggle("limiter", true)
                }
            }

            Text { text: "Manual preamp  ·  " + panel.db(panel.preamp); color: "#ddd"; font.pixelSize: 21 }
            Row {
                width: parent.width
                spacing: 6
                DspButton {
                    width: (controls.width - 12) / 3; text: "− 0.5"
                    enabled: config.ready && panel.preamp > -24
                    Accessible.name: "Lower manual preamp by 0.5 dB"
                    onClicked: panel.step("manual_preamp", panel.preamp, -0.5, -24, 12)
                }
                DspButton {
                    width: (controls.width - 12) / 3; text: "0"
                    enabled: config.ready
                    Accessible.name: "Reset manual preamp"
                    onClicked: config.update("manual_preamp", "0.0")
                }
                DspButton {
                    width: (controls.width - 12) / 3; text: "+ 0.5"
                    enabled: config.ready && panel.preamp < 12
                    Accessible.name: "Raise manual preamp by 0.5 dB"
                    onClicked: panel.step("manual_preamp", panel.preamp, 0.5, -24, 12)
                }
            }
        }
    }

    ListView {
        id: presets
        anchors { left: parent.left; right: parent.right; top: notice.bottom; bottom: parent.bottom; margins: 16 }
        visible: panel.choosingPreset
        clip: true
        spacing: 8
        boundsBehavior: Flickable.StopAtBounds
        model: [""].concat(config.presets)
        delegate: DspButton {
            width: presets.width
            enabled: config.ready && !config.busy
            text: modelData || "Inline INI"
            selected: modelData ? panel.preset === modelData : panel.preset.toLowerCase() === "none"
            onClicked: panel.selectPreset(modelData || "none")
        }
        footer: Text {
            width: presets.width
            height: visible ? implicitHeight + 20 : 0
            visible: config.presets.length === 0
            color: "#c5c5c5"
            font.pixelSize: 18
            wrapMode: Text.WordWrap
            text: "No AutoEQ presets found. Copy .txt files to WALKMAN/DSP."
        }
    }
}
