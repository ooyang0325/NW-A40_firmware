import QtQuick 2.2

FocusScope {
    id: panel
    width: 480
    height: 800
    signal closed()
    property var config
    property bool choosingPreset: false
    readonly property var sonyStyle: typeof viewstyle === "undefined" ? null : viewstyle
    readonly property string fontFamily: sonyStyle ? sonyStyle.font_family : ""
    readonly property bool canEdit: config.ready
    readonly property string preset: config.value("preset", "none") || "none"
    readonly property real balance: Number(config.value("balance", "0")) || 0
    readonly property real preamp: Number(config.value("manual_preamp", "0")) || 0

    function goBack() {
        if (choosingPreset)
            choosingPreset = false
        else
            closed()
    }

    function step(key, current, amount, low, high) {
        var target = Math.round((current + amount) * 2) / 2
        config.update(key, Math.max(low, Math.min(high, target)).toFixed(1))
    }

    function db(value) { return (value > 0 ? "+" : "") + value.toFixed(1) + " dB" }

    Component.onCompleted: forceActiveFocus()
    Keys.onPressed: {
        if (event.key === Qt.Key_Back || event.key === Qt.Key_Escape) {
            goBack()
            event.accepted = true
        }
    }
    onChoosingPresetChanged: if (choosingPreset) config.refreshPresets()

    Timer {
        interval: 2000
        running: panel.choosingPreset
        repeat: true
        onTriggered: config.refreshPresets()
    }

    Rectangle { anchors.fill: parent; color: "black" }
    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.AllButtons
        preventStealing: true
        onWheel: wheel.accepted = true
    }

    Rectangle {
        id: header
        width: parent.width; height: 88
        color: "black"
        DspButton {
            width: 68; height: parent.height
            backArrow: true
            Accessible.name: "Back"
            onClicked: panel.goBack()
        }
        Text {
            x: 68
            anchors.verticalCenter: parent.verticalCenter
            text: panel.choosingPreset ? "AutoEQ Preset" : "Custom DSP"
            color: panel.sonyStyle ? panel.sonyStyle.textcolor.L1 : "#f2f2f2"
            font {
                family: panel.fontFamily
                pixelSize: panel.sonyStyle ? panel.sonyStyle.textsize.L : 28
                weight: Font.Light
            }
        }
        Rectangle {
            anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
            height: 1; color: "#444444"
        }
    }

    Text {
        id: notice
        anchors { left: parent.left; right: parent.right; top: header.bottom; leftMargin: 20; rightMargin: 20 }
        text: config.error || (config.ready ? "" : "DSP settings unavailable. Check the DSP folder.")
        visible: text !== ""
        height: visible ? implicitHeight + 20 : 0
        verticalAlignment: Text.AlignVCenter
        color: "#bbb"
        font { family: panel.fontFamily; pixelSize: 18 }
        wrapMode: Text.WordWrap
    }

    Flickable {
        id: settings
        anchors { left: parent.left; right: parent.right; top: notice.bottom; bottom: parent.bottom }
        visible: !panel.choosingPreset
        contentWidth: width
        contentHeight: controls.height
        clip: true
        boundsBehavior: Flickable.StopAtBounds

        Column {
            id: controls
            width: settings.width

            Repeater {
                model: [
                    { title: "Processing", section: true },
                    { title: "Master Bypass", key: "bypass", initial: false },
                    { title: "Parametric EQ", key: "eq", initial: true }
                ]
                delegate: Loader {
                    width: controls.width
                    property var rowData: modelData
                    sourceComponent: rowData.section ? category : toggleRow
                }
            }

            DspButton {
                width: parent.width
                text: "AutoEQ Preset"
                detail: panel.preset.toLowerCase() === "none" ? "Inline EQ" : panel.preset
                chevron: true
                enabled: panel.canEdit
                onClicked: panel.choosingPreset = true
            }

            Repeater {
                model: [
                    { title: "Sound Signature", key: "tuning", initial: "off",
                      names: ["Off", "WM1A", "WM1Z", "DMP-Z1"], values: ["off", "wm1a", "wm1z", "dmpz1"] },
                    { title: "Resampler", key: "resampler", initial: "neon",
                      names: ["NEON", "HQ", "VHQ"], values: ["neon", "soxr_hq", "soxr_vhq"] },
                    { title: "Phase", key: "resampler_phase", initial: "linear",
                      names: ["Linear", "Min"], values: ["linear", "min_phase"] },
                    { title: "bs2b Crossfeed", key: "crossfeed", initial: "off",
                      names: ["Off", "Default", "Chu Moy", "Jan Meier"], values: ["off", "default", "chu_moy", "jan_meier"] },
                    { title: "ReplayGain", key: "replaygain", initial: "track",
                      names: ["Off", "Track", "Album"], values: ["off", "track", "album"] }
                ]
                delegate: Column {
                    id: choices
                    width: controls.width
                    property var choice: modelData
                    property string value: config.value(choice.key, choice.initial).toLowerCase()
                                           .replace(/^chu$/, "chu_moy").replace(/^jan$/, "jan_meier")
                    Loader {
                        width: parent.width
                        property var rowData: choices.choice
                        sourceComponent: category
                    }
                    Row {
                        width: parent.width
                        Repeater {
                            model: choices.choice.names
                            DspButton {
                                width: choices.width / choices.choice.names.length
                                compact: true
                                text: modelData
                                selected: choices.value === choices.choice.values[index]
                                enabled: panel.canEdit
                                Accessible.name: choices.choice.title + ": " + text
                                onClicked: config.update(choices.choice.key, choices.choice.values[index])
                            }
                        }
                    }
                }
            }

            Repeater {
                model: [
                    { title: "Level", section: true },
                    { title: "Auto-Preamp", key: "auto_preamp", initial: true },
                    { title: "Limiter", key: "limiter", initial: true }
                ]
                delegate: Loader {
                    width: controls.width
                    property var rowData: modelData
                    sourceComponent: rowData.section ? category : toggleRow
                }
            }

            Repeater {
                model: [
                    { title: "L/R Balance", key: "balance", low: -12, high: 12 },
                    { title: "Manual Preamp", key: "manual_preamp", low: -24, high: 12 }
                ]
                delegate: Column {
                    id: adjustment
                    width: controls.width
                    property var adjustmentData: modelData
                    property real amount: adjustmentData.key === "balance" ? panel.balance : panel.preamp
                    Loader {
                        width: parent.width
                        property var rowData: { return {
                            title: adjustment.adjustmentData.title + "  ·  " +
                                   (adjustment.adjustmentData.key === "balance" && adjustment.amount !== 0 ?
                                    (adjustment.amount < 0 ? "L " : "R ") + panel.db(Math.abs(adjustment.amount)).replace("+", "") :
                                    panel.db(adjustment.amount))
                        } }
                        sourceComponent: category
                    }
                    Row {
                        width: parent.width
                        Repeater {
                            model: [-0.5, 0, 0.5]
                            DspButton {
                                width: adjustment.width / 3
                                compact: true
                                text: modelData < 0 ? "− 0.5" : modelData > 0 ? "+ 0.5" : "Reset"
                                enabled: panel.canEdit && (modelData < 0 ? adjustment.amount > adjustment.adjustmentData.low :
                                                           modelData > 0 ? adjustment.amount < adjustment.adjustmentData.high : true)
                                Accessible.name: adjustment.adjustmentData.title + ": " + text
                                onClicked: {
                                    var row = adjustment.adjustmentData
                                    if (modelData)
                                        panel.step(row.key, adjustment.amount, modelData, row.low, row.high)
                                    else
                                        config.update(row.key, "0.0")
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    Component {
        id: category
        Item {
            implicitHeight: 84
            Text {
                anchors { left: parent.left; bottom: parent.bottom; leftMargin: 20; bottomMargin: 8 }
                text: rowData.title
                color: panel.sonyStyle ? panel.sonyStyle.textcolor.L1 : "#bbb"
                font { family: panel.fontFamily; pixelSize: panel.sonyStyle ? panel.sonyStyle.textsize.S : 20 }
            }
            Rectangle {
                anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
                height: 1; color: "#333333"
            }
        }
    }

    Component {
        id: toggleRow
        DspButton {
            text: rowData.title
            switchRow: true
            selected: config.isOn(rowData.key, rowData.initial)
            enabled: panel.canEdit
            Accessible.name: text + (selected ? ", On" : ", Off")
            onClicked: config.toggle(rowData.key, rowData.initial)
        }
    }

    ListView {
        id: presets
        anchors { left: parent.left; right: parent.right; top: notice.bottom; bottom: parent.bottom }
        visible: panel.choosingPreset
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        model: [""].concat(config.presets)
        delegate: DspButton {
            width: presets.width
            enabled: panel.canEdit
            text: modelData || "Inline EQ"
            selected: modelData ? panel.preset === modelData : panel.preset.toLowerCase() === "none"
            onClicked: {
                config.update("preset", modelData || "none")
                panel.choosingPreset = false
            }
        }
        footer: Text {
            x: 20; width: presets.width - 40
            height: visible ? implicitHeight + 20 : 0
            visible: config.presets.length === 0
            verticalAlignment: Text.AlignVCenter
            color: "#aaa"
            font { family: panel.fontFamily; pixelSize: 18 }
            wrapMode: Text.WordWrap
            text: "No AutoEQ presets found. Copy .txt files to WALKMAN/DSP."
        }
    }
}
