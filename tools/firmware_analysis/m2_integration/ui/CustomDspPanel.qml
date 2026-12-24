import QtQuick 2.2

FocusScope {
    id: panel
    width: 480
    height: 800
    signal closed()
    property var config
    property bool choosingPreset: false
    property bool showingChain: false
    property bool dismissing: false
    property var chainData: null
    property var sysDspData: null
    property var srcData: null
    property var vfsCodec: null
    readonly property bool subviewOpen: choosingPreset || showingChain
    readonly property var sonyStyle: typeof viewstyle === "undefined" ? null : viewstyle
    readonly property string fontFamily: sonyStyle ? sonyStyle.font_family : ""
    readonly property bool canEdit: config.ready
    readonly property string preset: config.value("preset", "none") || "none"
    readonly property real balance: Number(config.value("balance", "0")) || 0
    readonly property real preamp: Number(config.value("manual_preamp", "0")) || 0
    readonly property bool usbToBt: !/^(0|false|off|no)$/i.test(config.value("usb_to_bt", "1"))
    readonly property bool ldac24Bit: !/^(0|false|off|no)$/i.test(config.value("ldac_24bit", "1"))
    readonly property bool opusOgg: !/^(0|false|off|no)$/i.test(config.value("opus_ogg", "1"))

    function goBack() {
        if (dismissing)
            return
        if (showingChain)
            showingChain = false
        else if (choosingPreset)
            choosingPreset = false
        else {
            dismissing = true
            sheetSlide.duration = 220
            sheetSlide.easing.type = Easing.OutCubic
            sheet.x = panel.width
        }
    }

    function step(key, current, amount, low, high) {
        var target = Math.round((current + amount) * 2) / 2
        config.update(key, Math.max(low, Math.min(high, target)).toFixed(1))
    }

    function db(value) { return (value > 0 ? "+" : "") + value.toFixed(1) + " dB" }

    function fetchJson(url, done) {
        var xhr = new XMLHttpRequest()
        try {
            xhr.open("GET", url, true)
            xhr.onreadystatechange = function() {
                if (xhr.readyState === XMLHttpRequest.DONE) {
                    var parsed = null
                    if (xhr.responseText) {
                        try { parsed = JSON.parse(xhr.responseText) } catch (e) { parsed = null }
                    }
                    done(parsed)
                }
            }
            xhr.send(null)
        } catch (e) {
            done(null)
        }
    }

    function refreshChain() {
        fetchJson("file:///tmp/custom_dsp_chain.json", function(wired) {
            fetchJson("file:///tmp/custom_dsp_chain_bt.json", function(bt) {
                var chosen = null
                var wiredLive = wired && wired.active === true
                var btLive = bt && bt.active === true
                if (wiredLive && btLive) {
                    chosen = (Number(bt.updated_ms) || 0) > (Number(wired.updated_ms) || 0) ? bt : wired
                } else if (wiredLive) {
                    chosen = wired
                } else if (btLive) {
                    chosen = bt
                }
                chainData = chosen
                sysDspData = btLive && chosen === bt && !bt.sys_seen && wired && wired.sys_seen ? wired : chosen
                srcData = (btLive && chosen === bt && !bt.src_active && wired &&
                           (wired.src_active || ((Number(wired.src_in_rate) || 0) > 0 &&
                            (Number(wired.src_out_rate) || 0) === (Number(bt.sample_rate) || 0))))
                          ? wired : chosen
            })
        })
        fetchJson("file:///tmp/custom_dsp_vfs_codec.json", function(vfs) {
            vfsCodec = (vfs && vfs.active === true) ? vfs : null
        })
    }

    function fmtRate(hz) {
        var n = Number(hz) || 0
        if (n <= 0)
            return "—"
        return (n / 1000).toFixed(1) + " kHz"
    }

    function titleCase(str) {
        if (!str)
            return "Off"
        return str.charAt(0).toUpperCase() + str.slice(1)
    }

    function cfgResamplerName(val) {
        var v = (val || "neon").toLowerCase()
        if (v === "soxr_hq") return "libsoxr HQ"
        if (v === "soxr_vhq") return "libsoxr VHQ"
        return "NEON"
    }

    function cfgPhaseName(val) {
        return (val || "linear").toLowerCase() === "min_phase" ? "Min Phase" : "Linear"
    }

    function cfgTuningInfo(val, bandsOverride) {
        var v = (val || "off").toLowerCase()
        if (v === "wm1a") return { label: "WM1A", desc: (bandsOverride || 2) + "-band Neutral-Warm", on: true }
        if (v === "wm1z") return { label: "WM1Z", desc: (bandsOverride || 4) + "-band OFC Warm", on: true }
        if (v === "dmpz1" || v === "dmp-z1") return { label: "DMP-Z1", desc: (bandsOverride || 4) + "-band Reference", on: true }
        return { label: "Off", desc: "Flat / Stock", on: false }
    }

    function cfgCrossfeedInfo(val, cutoffOverride, feedOverride) {
        var v = (val || "off").toLowerCase()
        if (v === "off") return { label: "Off", detail: "Off", on: false }
        var hz = cutoffOverride || (v === "jan_meier" || v === "jan" ? 650 : 700)
        var fd = feedOverride !== undefined && feedOverride !== null ? Number(feedOverride) :
                 (v === "chu_moy" || v === "chu" ? 6.0 : (v === "jan_meier" || v === "jan" ? 9.5 : 4.5))
        var name = v === "chu_moy" || v === "chu" ? "Chu Moy" :
                   (v === "jan_meier" || v === "jan" ? "Jan Meier" :
                   (v === "custom" ? "Custom" : "Default"))
        return { label: name, detail: name + " · " + hz + " Hz / " + fd.toFixed(1) + " dB", on: true }
    }

    Component.onCompleted: {
        forceActiveFocus()
        sheet.x = 0
    }
    Keys.onPressed: {
        if (event.key === Qt.Key_Back || event.key === Qt.Key_Escape) {
            goBack()
            event.accepted = true
        }
    }
    onChoosingPresetChanged: {
        if (choosingPreset) {
            showingChain = false
            config.refreshPresets()
        }
    }
    onShowingChainChanged: {
        if (showingChain) {
            choosingPreset = false
            refreshChain()
        }
    }

    Timer {
        interval: 2000
        running: panel.choosingPreset
        repeat: true
        onTriggered: config.refreshPresets()
    }

    Timer {
        interval: 1000
        running: panel.visible && panel.showingChain
        repeat: true
        triggeredOnStart: true
        onTriggered: panel.refreshChain()
    }

    Rectangle {
        anchors.fill: parent
        color: "black"
        opacity: Math.max(0, Math.min(0.6, (1.0 - sheet.x / panel.width) * 0.6))
    }
    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.AllButtons
        preventStealing: true
        onWheel: wheel.accepted = true
    }

    Item {
        id: sheet
        width: parent.width
        height: parent.height
        x: panel.width
        Behavior on x {
            NumberAnimation {
                id: sheetSlide
                duration: 280
                easing.type: Easing.OutQuint
                onRunningChanged: {
                    if (!running && panel.dismissing && sheet.x >= panel.width)
                        panel.closed()
                }
            }
        }

    Rectangle { anchors.fill: parent; color: "black" }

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
            text: panel.showingChain ? "Signal Path" : panel.choosingPreset ? "AutoEQ Preset" : "Custom DSP"
            color: panel.sonyStyle ? panel.sonyStyle.textcolor.L1 : "#f2f2f2"
            font {
                family: panel.fontFamily
                pixelSize: panel.sonyStyle ? panel.sonyStyle.textsize.L : 28
                weight: Font.Light
            }
        }
        Rectangle {
            id: signalPathBtn
            anchors { right: parent.right; rightMargin: 16; verticalCenter: parent.verticalCenter }
            width: 128
            height: 40
            radius: 4
            color: signalPathTouch.pressed ? "#2a2410" : (panel.showingChain ? "#221d0c" : "#18181a")
            Behavior on color { ColorAnimation { duration: signalPathTouch.pressed ? 40 : 160; easing.type: Easing.OutQuad } }
            border.width: 1
            border.color: panel.showingChain ? "#d4af37" : "#444444"
            Behavior on border.color { ColorAnimation { duration: 180; easing.type: Easing.OutQuad } }
            scale: signalPathTouch.pressed ? 0.94 : 1.0
            Behavior on scale { NumberAnimation { duration: signalPathTouch.pressed ? 45 : 150; easing.type: Easing.OutCubic } }
            Accessible.role: Accessible.Button
            Accessible.name: "Signal Path"
            Row {
                anchors.centerIn: parent
                spacing: 7
                Rectangle {
                    width: 7; height: 7; radius: 4
                    anchors.verticalCenter: parent.verticalCenter
                    color: panel.showingChain || (panel.chainData && panel.chainData.active) ? "#d4af37" : "#666666"
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: "Signal Path"
                    color: panel.showingChain ? "#d4af37" : "#e0e0e0"
                    font { family: panel.fontFamily; pixelSize: 16; weight: Font.Light }
                }
            }
            MouseArea {
                id: signalPathTouch
                anchors.fill: parent
                onClicked: panel.showingChain = !panel.showingChain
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
        x: panel.subviewOpen ? -88 : 0
        width: parent.width
        anchors { top: notice.bottom; bottom: parent.bottom }
        visible: presetsLoader.x > 0 && chainLoader.x > 0
        opacity: panel.subviewOpen ? 0.45 : 1.0
        Behavior on x { NumberAnimation { duration: 260; easing.type: Easing.OutQuart } }
        Behavior on opacity { NumberAnimation { duration: 240; easing.type: Easing.OutQuad } }
        contentWidth: width
        contentHeight: controls.height
        clip: true
        pressDelay: 0
        flickDeceleration: 2400
        maximumFlickVelocity: 6500
        boundsBehavior: Flickable.DragAndOvershootBounds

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
                    Item {
                        width: parent.width
                        height: 54
                        property int selectedIdx: {
                            for (var i = 0; i < choices.choice.values.length; ++i) {
                                if (choices.value === choices.choice.values[i])
                                    return i
                            }
                            return 0
                        }
                        Row {
                            anchors.fill: parent
                            Repeater {
                                model: choices.choice.names
                                DspButton {
                                    width: choices.width / choices.choice.names.length
                                    compact: true
                                    divider: false
                                    text: modelData
                                    selected: choices.value === choices.choice.values[index]
                                    enabled: panel.canEdit
                                    Accessible.name: choices.choice.title + ": " + text
                                    onClicked: config.update(choices.choice.key, choices.choice.values[index])
                                }
                            }
                        }
                        Rectangle {
                            anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
                            height: 1; color: "#333333"
                        }
                        Rectangle {
                            height: 2
                            width: choices.width / choices.choice.names.length
                            x: parent.selectedIdx * width
                            anchors.bottom: parent.bottom
                            color: "#90bec8"
                            Behavior on x { NumberAnimation { duration: 220; easing.type: Easing.OutCubic } }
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

            Loader {
                width: controls.width
                property var rowData: { return { title: "Routing" } }
                sourceComponent: category
            }

            DspButton {
                width: controls.width
                text: "USB DAC -> BT TX"
                detail: "Route PC USB audio to Bluetooth (LDAC/aptX)"
                switchRow: true
                selected: panel.usbToBt
                enabled: panel.canEdit
                Accessible.name: text + (selected ? ", On" : ", Off")
                onClicked: config.update("usb_to_bt", panel.usbToBt ? "0" : "1")
            }

            DspButton {
                width: controls.width
                text: "24-bit LDAC (S32_LE)"
                detail: "32-bit PCM & 64-bit DSP to LDAC encoder"
                switchRow: true
                selected: panel.ldac24Bit
                enabled: panel.canEdit
                Accessible.name: text + (selected ? ", On" : ", Off")
                onClicked: config.update("ldac_24bit", panel.ldac24Bit ? "0" : "1")
            }

            DspButton {
                width: controls.width
                text: "Opus / Ogg Vorbis (VFS)"
                detail: "Virtual 24-bit FLAC decoding for .opus and .ogg"
                switchRow: true
                selected: panel.opusOgg
                enabled: panel.canEdit
                Accessible.name: text + (selected ? ", On" : ", Off")
                onClicked: config.update("opus_ogg", panel.opusOgg ? "0" : "1")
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

    Loader {
        id: presetsLoader
        x: panel.choosingPreset && !panel.showingChain ? 0 : panel.width
        width: parent.width
        anchors { top: notice.bottom; bottom: parent.bottom }
        visible: x < panel.width
        active: panel.choosingPreset || visible
        Behavior on x { NumberAnimation { duration: 260; easing.type: Easing.OutQuart } }
        sourceComponent: Item {
            Rectangle { anchors.fill: parent; color: "black" }
            ListView {
                id: presets
                anchors.fill: parent
                clip: true
                pressDelay: 0
                flickDeceleration: 2400
                maximumFlickVelocity: 6500
                boundsBehavior: Flickable.DragAndOvershootBounds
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
    }

    Loader {
        id: chainLoader
        x: panel.showingChain ? 0 : panel.width
        width: parent.width
        anchors { top: notice.bottom; bottom: parent.bottom }
        visible: x < panel.width
        active: panel.showingChain || visible
        Behavior on x { NumberAnimation { duration: 260; easing.type: Easing.OutQuart } }
        sourceComponent: Item {
            Rectangle { anchors.fill: parent; color: "black" }
            Flickable {
                id: chainView
                anchors.fill: parent
                contentWidth: width
                contentHeight: chainCol.height + 28
                clip: true
                pressDelay: 0
                flickDeceleration: 2400
                maximumFlickVelocity: 6500
                boundsBehavior: Flickable.DragAndOvershootBounds

        readonly property var live: panel.chainData
        readonly property bool isLive: live !== null && live.active === true
        readonly property var vfs: panel.vfsCodec
        readonly property bool isVfsActive: vfs !== null && vfs.active === true
        readonly property string vfsLabel: {
            if (!isVfsActive)
                return ""
            var codecName = vfs.codec || "VFS"
            var bits = Number(vfs.bits) || 24
            return codecName + " (" + bits + "-bit VFS)"
        }
        readonly property bool isBypass: isLive ? !!live.bypass : config.isOn("bypass", false)
        readonly property bool isBitPerfect: isLive && !!live.bit_perfect
        readonly property bool eqOn: isLive ? !!live.eq_enabled : config.isOn("eq", false)
        readonly property string eqPreset: isLive ? (live.preset || "none") : panel.preset
        readonly property int eqBands: isLive ? (Number(live.eq_bands) || 0) : 0
        readonly property string dspPath: isLive ? (live.dsp_path || (isBitPerfect ? "Bit-Perfect" : "64-bit Biquad")) : (isBypass ? "Bypassed" : "64-bit Biquad")
        readonly property string routeLabel: {
            if (!isLive)
                return "Idle (Config Preview)"
            var r = live.route || "3.5mm Wired"
            var btCodec = live.bt_codec || ""
            if (live.usb_in) {
                if (r.indexOf("Bluetooth") >= 0)
                    return btCodec ? ("USB DAC -> Bluetooth (" + btCodec + ")") : "USB DAC -> Bluetooth"
                return r === "USB DAC" ? "USB DAC -> 3.5mm Wired" : ("USB DAC -> " + r)
            }
            if (btCodec && r.indexOf("Bluetooth") >= 0 && r.indexOf(btCodec) < 0)
                return r + " (" + btCodec + ")"
            return r
        }
        readonly property string formatLabel: {
            if (!isLive)
                return ""
            var fmt = live.format || "S32_LE"
            if (fmt === "S32_LE" && (routeLabel.indexOf("LDAC") >= 0 || (live.bt_codec || "").toUpperCase().indexOf("LDAC") >= 0))
                return "S32_LE (24-bit LDAC)"
            return fmt
        }
        readonly property var tuningInfo: panel.cfgTuningInfo(
            isLive ? live.tuning : config.value("tuning", "off"),
            isLive ? live.tuning_bands : 0
        )
        readonly property var crossfeedInfo: panel.cfgCrossfeedInfo(
            isLive ? live.crossfeed : config.value("crossfeed", "off"),
            isLive ? live.crossfeed_cutoff_hz : 0,
            isLive ? live.crossfeed_feed_db : null
        )
        readonly property string rgLabel: panel.titleCase(isLive ? (live.replaygain || "off") : config.value("replaygain", "off"))
        readonly property bool autoPreampOn: isLive ? !!live.auto_preamp : config.isOn("auto_preamp", true)
        readonly property real manualPreampVal: isLive ? (Number(live.manual_preamp_db) || 0) : panel.preamp
        readonly property real balanceVal: isLive ? (Number(live.balance_db) || 0) : panel.balance
        readonly property bool limiterOn: isLive ? !!live.limiter : config.isOn("limiter", false)
        readonly property var sysDspInfo: {
            var src = live
            var sys = panel.sysDspData || {}
            var sysSeen = !!sys.sys_seen
            var sysDirect = !!sys.sys_direct_source
            var sysDisabled = !!sys.sys_effects_disabled
            var sysClearAudio = !!sys.sys_clearaudio
            var sysEqOn = !!sys.sys_eq_enabled
            var sysEqType = sys.sys_eq_type || "Off"
            var sysEq10 = sys.sys_eq10_db || []
            var sysDsee = sys.sys_dsee || "Off"
            var sysDcPhase = sys.sys_dc_phase || "Off"
            var sysDynNorm = !!sys.sys_dyn_norm
            var sysVinyl = sys.sys_vinyl || "Off"
            var sysVpt = sys.sys_vpt || "Off"

            var items = []
            if (sysClearAudio) items.push("ClearAudio+")
            if (sysEqOn) {
                var eqLabel = sysEqType !== "Off" ? sysEqType : "EQ"
                if (sysEqType === "10-Band EQ") {
                    for (var i = 0; i < sysEq10.length; ++i) {
                        if (sysEq10[i] !== 0) {
                            eqLabel = "10-Band EQ (dB, Wired+BT)"
                            break
                        }
                    }
                }
                items.push(eqLabel)
            }
            if (sysDsee !== "Off") {
                items.push((src !== null && src.sample_rate >= 88200)
                    ? (sysDsee + " (→ " + panel.fmtRate(src.sample_rate) + ")")
                    : sysDsee)
            }
            if (sysDcPhase !== "Off") items.push("DC Phase: " + sysDcPhase)
            if (sysVinyl !== "Off") items.push("Vinyl: " + sysVinyl)
            if (sysDynNorm) items.push("Dyn. Norm")
            if (sysVpt !== "Off") items.push("VPT: " + sysVpt)

            if (sysDirect) {
                return { badge: "Direct Source", gold: true, body: "Direct Source: ON · Sony effects bypassed" }
            }
            if (sysDisabled) {
                return { badge: "Bypassed", gold: false, body: "Sony effects bypassed" }
            }
            if (items.length > 0) {
                return { badge: "Active", gold: true, body: items.join("  ·  ") }
            }
            if (sysSeen) {
                return { badge: "All Off", gold: false, body: "No Sony effects active" }
            }
            return { badge: "Waiting", gold: false, body: "Waiting for Sony SoundService sync..." }
        }

        Column {
            id: chainCol
            x: 16
            y: 12
            width: chainView.width - 32
            spacing: 6

            // 1. Output & Format
            Rectangle {
                width: chainCol.width
                height: card1Col.implicitHeight + 24
                radius: 6
                color: "#141416"
                border.width: 1
                border.color: chainView.isLive ? "#5c4b16" : "#2c2c30"

                Column {
                    id: card1Col
                    anchors { left: parent.left; right: parent.right; top: parent.top; margins: 12 }
                    spacing: 6

                    Item {
                        width: parent.width; height: 26
                        Text {
                            anchors { left: parent.left; verticalCenter: parent.verticalCenter }
                            text: "1 · OUTPUT & FORMAT"
                            color: "#a6a6a6"
                            font { family: panel.fontFamily; pixelSize: 13; letterSpacing: 1 }
                        }
                        Rectangle {
                            anchors { right: parent.right; verticalCenter: parent.verticalCenter }
                            width: badge1Text.implicitWidth + 16; height: 22; radius: 11
                            color: chainView.isLive ? "#2a220a" : "#1f1f22"
                            border.width: 1
                            border.color: chainView.isLive ? "#d4af37" : "#3a3a3e"
                            Text {
                                id: badge1Text
                                anchors.centerIn: parent
                                text: !chainView.isLive ? "Idle" : (chainView.isBitPerfect ? "Bit-Perfect" : "Active DSP")
                                color: chainView.isLive ? "#d4af37" : "#888888"
                                font { family: panel.fontFamily; pixelSize: 12 }
                            }
                        }
                    }

                    Text {
                        width: parent.width
                        text: chainView.routeLabel
                        elide: Text.ElideRight
                        color: "#f2f2f2"
                        font { family: panel.fontFamily; pixelSize: 20; weight: Font.Light }
                    }

                    Text {
                        width: parent.width
                        text: chainView.isLive
                              ? ((chainView.isVfsActive ? (chainView.vfsLabel + "  ·  ") : "") +
                                 panel.fmtRate(chainView.live.sample_rate) + "  ·  " + chainView.formatLabel + "  ·  " + (chainView.live.channels || 2) + "ch")
                              : (chainView.isVfsActive
                                 ? (chainView.vfsLabel + "  ·  " + panel.fmtRate(chainView.vfs.sample_rate) + "  ·  " + (chainView.vfs.channels || 2) + "ch")
                                 : "Waiting for active playback stream")
                        elide: Text.ElideRight
                        color: (chainView.isLive || chainView.isVfsActive) ? "#d4af37" : "#777777"
                        font { family: panel.fontFamily; pixelSize: 15 }
                    }
                }
            }

            Text { anchors.horizontalCenter: parent.horizontalCenter; text: "↓"; color: "#555555"; font.pixelSize: 15 }

            // 2. System DSP (Sony)
            Rectangle {
                width: chainCol.width
                height: cardSysCol.implicitHeight + 24
                radius: 6
                color: "#141416"
                border.width: 1
                border.color: chainView.sysDspInfo.gold ? "#5c4b16" : "#2c2c30"

                Column {
                    id: cardSysCol
                    anchors { left: parent.left; right: parent.right; top: parent.top; margins: 12 }
                    spacing: 5

                    Item {
                        width: parent.width; height: 26
                        Text {
                            anchors { left: parent.left; verticalCenter: parent.verticalCenter }
                            text: "2 · SYSTEM DSP (SONY)"
                            color: "#a6a6a6"
                            font { family: panel.fontFamily; pixelSize: 13; letterSpacing: 1 }
                        }
                        Rectangle {
                            anchors { right: parent.right; verticalCenter: parent.verticalCenter }
                            width: badgeSysText.implicitWidth + 16; height: 22; radius: 11
                            color: chainView.sysDspInfo.gold ? "#2a220a" : "#1f1f22"
                            border.width: 1
                            border.color: chainView.sysDspInfo.gold ? "#d4af37" : "#3a3a3e"
                            Text {
                                id: badgeSysText
                                anchors.centerIn: parent
                                text: chainView.sysDspInfo.badge
                                color: chainView.sysDspInfo.gold ? "#d4af37" : "#888888"
                                font { family: panel.fontFamily; pixelSize: 12 }
                            }
                        }
                    }

                    Text {
                        width: parent.width
                        text: chainView.sysDspInfo.body
                        wrapMode: Text.WordWrap
                        maximumLineCount: 3
                        elide: Text.ElideRight
                        color: chainView.sysDspInfo.gold ? "#f2f2f2" : "#888888"
                        font { family: panel.fontFamily; pixelSize: 16; weight: Font.Light }
                    }
                }
            }

            Text { anchors.horizontalCenter: parent.horizontalCenter; text: "↓"; color: "#555555"; font.pixelSize: 15 }

            // 3. Resampler (SRC)
            Rectangle {
                property var srcObj: panel.srcData
                property bool srcOn: chainView.isLive && srcObj !== null &&
                                     (!!srcObj.src_active || (srcObj !== chainView.live && (Number(srcObj.src_in_rate) || 0) > 0 &&
                                      (Number(srcObj.src_out_rate) || 0) > 0))
                width: chainCol.width
                height: card2Col.implicitHeight + 24
                radius: 6
                color: "#141416"
                border.width: 1
                border.color: srcOn ? "#5c4b16" : "#2c2c30"

                Column {
                    id: card2Col
                    anchors { left: parent.left; right: parent.right; top: parent.top; margins: 12 }
                    spacing: 5

                    Item {
                        width: parent.width; height: 26
                        Text {
                            anchors { left: parent.left; verticalCenter: parent.verticalCenter }
                            text: "3 · RESAMPLER (SRC)"
                            color: "#a6a6a6"
                            font { family: panel.fontFamily; pixelSize: 13; letterSpacing: 1 }
                        }
                        Rectangle {
                            anchors { right: parent.right; verticalCenter: parent.verticalCenter }
                            width: badge2Text.implicitWidth + 16; height: 22; radius: 11
                            property bool srcOn: parent.parent.parent.srcOn
                            color: srcOn ? "#2a220a" : "#1f1f22"
                            border.width: 1
                            border.color: srcOn ? "#d4af37" : "#3a3a3e"
                            Text {
                                id: badge2Text
                                anchors.centerIn: parent
                                text: parent.srcOn ? "SRC Active" : "Direct"
                                color: parent.srcOn ? "#d4af37" : "#888888"
                                font { family: panel.fontFamily; pixelSize: 12 }
                            }
                        }
                    }

                    Text {
                        width: parent.width
                        text: (chainView.isLive && parent.parent.srcObj && parent.parent.srcObj.src_engine ? parent.parent.srcObj.src_engine : panel.cfgResamplerName(config.value("resampler", "neon"))) +
                              "  ·  " +
                              (chainView.isLive && parent.parent.srcObj && parent.parent.srcObj.src_phase ? parent.parent.srcObj.src_phase : panel.cfgPhaseName(config.value("resampler_phase", "linear"))) + " Phase"
                        elide: Text.ElideRight
                        color: "#f2f2f2"
                        font { family: panel.fontFamily; pixelSize: 17; weight: Font.Light }
                    }

                    Text {
                        width: parent.width
                        text: parent.parent.srcOn
                              ? (panel.fmtRate(parent.parent.srcObj.src_in_rate) + " → " + panel.fmtRate(parent.parent.srcObj.src_out_rate))
                              : "Direct / No SRC"
                        color: parent.parent.srcOn ? "#d4af37" : "#888888"
                        font { family: panel.fontFamily; pixelSize: 15 }
                    }
                }
            }

            Text { anchors.horizontalCenter: parent.horizontalCenter; text: "↓"; color: "#555555"; font.pixelSize: 15 }

            // 4. PEQ / AutoEQ
            Rectangle {
                width: chainCol.width
                height: card3Col.implicitHeight + 24
                radius: 6
                color: "#141416"
                border.width: 1
                border.color: (chainView.eqOn && !chainView.isBypass) ? "#5c4b16" : "#2c2c30"

                Column {
                    id: card3Col
                    anchors { left: parent.left; right: parent.right; top: parent.top; margins: 12 }
                    spacing: 5

                    Item {
                        width: parent.width; height: 26
                        Text {
                            anchors { left: parent.left; verticalCenter: parent.verticalCenter }
                            text: "4 · PEQ / AUTOEQ"
                            color: "#a6a6a6"
                            font { family: panel.fontFamily; pixelSize: 13; letterSpacing: 1 }
                        }
                        Rectangle {
                            anchors { right: parent.right; verticalCenter: parent.verticalCenter }
                            width: badge3Text.implicitWidth + 16; height: 22; radius: 11
                            property bool activeEq: chainView.eqOn && !chainView.isBypass
                            color: activeEq ? "#2a220a" : "#1f1f22"
                            border.width: 1
                            border.color: activeEq ? "#d4af37" : "#3a3a3e"
                            Text {
                                id: badge3Text
                                anchors.centerIn: parent
                                text: chainView.isBypass ? "Bypass" : (chainView.eqOn ? "ON" : "OFF")
                                color: (chainView.eqOn && !chainView.isBypass) ? "#d4af37" : "#888888"
                                font { family: panel.fontFamily; pixelSize: 12 }
                            }
                        }
                    }

                    Text {
                        width: parent.width
                        text: chainView.eqPreset.toLowerCase() === "none" ? "Manual / None" : chainView.eqPreset
                        elide: Text.ElideRight
                        color: "#f2f2f2"
                        font { family: panel.fontFamily; pixelSize: 17; weight: Font.Light }
                    }

                    Text {
                        width: parent.width
                        text: (chainView.isLive ? (chainView.eqBands + " bands  ·  ") : "") + chainView.dspPath
                        elide: Text.ElideRight
                        color: "#9a9a9a"
                        font { family: panel.fontFamily; pixelSize: 14 }
                    }
                }
            }

            Text { anchors.horizontalCenter: parent.horizontalCenter; text: "↓"; color: "#555555"; font.pixelSize: 15 }

            // 5. Sound Signature
            Rectangle {
                width: chainCol.width
                height: card4Col.implicitHeight + 24
                radius: 6
                color: "#141416"
                border.width: 1
                border.color: (chainView.tuningInfo.on && !chainView.isBypass) ? "#5c4b16" : "#2c2c30"

                Column {
                    id: card4Col
                    anchors { left: parent.left; right: parent.right; top: parent.top; margins: 12 }
                    spacing: 5

                    Item {
                        width: parent.width; height: 26
                        Text {
                            anchors { left: parent.left; verticalCenter: parent.verticalCenter }
                            text: "5 · SOUND SIGNATURE"
                            color: "#a6a6a6"
                            font { family: panel.fontFamily; pixelSize: 13; letterSpacing: 1 }
                        }
                        Rectangle {
                            anchors { right: parent.right; verticalCenter: parent.verticalCenter }
                            width: badge4Text.implicitWidth + 16; height: 22; radius: 11
                            property bool activeSig: chainView.tuningInfo.on && !chainView.isBypass
                            color: activeSig ? "#2a220a" : "#1f1f22"
                            border.width: 1
                            border.color: activeSig ? "#d4af37" : "#3a3a3e"
                            Text {
                                id: badge4Text
                                anchors.centerIn: parent
                                text: (chainView.tuningInfo.on && !chainView.isBypass) ? chainView.tuningInfo.label : "OFF"
                                color: (chainView.tuningInfo.on && !chainView.isBypass) ? "#d4af37" : "#888888"
                                font { family: panel.fontFamily; pixelSize: 12 }
                            }
                        }
                    }

                    Text {
                        width: parent.width
                        text: chainView.tuningInfo.label + "  ·  " + chainView.tuningInfo.desc
                        elide: Text.ElideRight
                        color: "#f2f2f2"
                        font { family: panel.fontFamily; pixelSize: 17; weight: Font.Light }
                    }
                }
            }

            Text { anchors.horizontalCenter: parent.horizontalCenter; text: "↓"; color: "#555555"; font.pixelSize: 15 }

            // 6. Spatial & Gain
            Rectangle {
                width: chainCol.width
                height: card5Col.implicitHeight + 24
                radius: 6
                color: "#141416"
                border.width: 1
                border.color: ((chainView.crossfeedInfo.on || chainView.rgLabel !== "Off" || chainView.manualPreampVal !== 0 || chainView.balanceVal !== 0) && !chainView.isBypass) ? "#5c4b16" : "#2c2c30"

                Column {
                    id: card5Col
                    anchors { left: parent.left; right: parent.right; top: parent.top; margins: 12 }
                    spacing: 5

                    Item {
                        width: parent.width; height: 26
                        Text {
                            anchors { left: parent.left; verticalCenter: parent.verticalCenter }
                            text: "6 · SPATIAL & GAIN"
                            color: "#a6a6a6"
                            font { family: panel.fontFamily; pixelSize: 13; letterSpacing: 1 }
                        }
                        Rectangle {
                            anchors { right: parent.right; verticalCenter: parent.verticalCenter }
                            width: badge5Text.implicitWidth + 16; height: 22; radius: 11
                            property bool activeSg: !chainView.isBypass && (chainView.crossfeedInfo.on || chainView.rgLabel !== "Off" || chainView.manualPreampVal !== 0 || chainView.balanceVal !== 0)
                            color: activeSg ? "#2a220a" : "#1f1f22"
                            border.width: 1
                            border.color: activeSg ? "#d4af37" : "#3a3a3e"
                            Text {
                                id: badge5Text
                                anchors.centerIn: parent
                                text: (chainView.crossfeedInfo.on || chainView.rgLabel !== "Off" || chainView.manualPreampVal !== 0 || chainView.balanceVal !== 0) && !chainView.isBypass ? "Active" : "Unity"
                                color: (chainView.crossfeedInfo.on || chainView.rgLabel !== "Off" || chainView.manualPreampVal !== 0 || chainView.balanceVal !== 0) && !chainView.isBypass ? "#d4af37" : "#888888"
                                font { family: panel.fontFamily; pixelSize: 12 }
                            }
                        }
                    }

                    Text {
                        width: parent.width
                        text: "bs2b Crossfeed: " + chainView.crossfeedInfo.detail
                        elide: Text.ElideRight
                        color: "#f2f2f2"
                        font { family: panel.fontFamily; pixelSize: 15; weight: Font.Light }
                    }

                    Text {
                        width: parent.width
                        text: "ReplayGain: " + chainView.rgLabel + "  ·  L/R Balance: " +
                              (chainView.balanceVal === 0 ? "0.0 dB" : ((chainView.balanceVal < 0 ? "L " : "R ") + Math.abs(chainView.balanceVal).toFixed(1) + " dB"))
                        elide: Text.ElideRight
                        color: "#c8c8c8"
                        font { family: panel.fontFamily; pixelSize: 14 }
                    }

                    Text {
                        width: parent.width
                        text: chainView.isLive
                              ? ("Preamp: Auto " + (chainView.autoPreampOn ? panel.db(Number(chainView.live.preamp_db) || 0) : "Off") +
                                 " · Manual " + panel.db(chainView.manualPreampVal) +
                                 " · Eff " + panel.db(Number(chainView.live.effective_gain_db) || 0))
                              : ("Preamp: Auto " + (chainView.autoPreampOn ? "On" : "Off") +
                                 " · Manual " + panel.db(chainView.manualPreampVal))
                        elide: Text.ElideRight
                        color: "#9a9a9a"
                        font { family: panel.fontFamily; pixelSize: 14 }
                    }
                }
            }

            Text { anchors.horizontalCenter: parent.horizontalCenter; text: "↓"; color: "#555555"; font.pixelSize: 15 }

            // 7. Protection
            Rectangle {
                width: chainCol.width
                height: card6Col.implicitHeight + 24
                radius: 6
                color: "#141416"
                border.width: 1
                border.color: (chainView.limiterOn && !chainView.isBypass) ? "#5c4b16" : "#2c2c30"

                Column {
                    id: card6Col
                    anchors { left: parent.left; right: parent.right; top: parent.top; margins: 12 }
                    spacing: 5

                    Item {
                        width: parent.width; height: 26
                        Text {
                            anchors { left: parent.left; verticalCenter: parent.verticalCenter }
                            text: "7 · PROTECTION"
                            color: "#a6a6a6"
                            font { family: panel.fontFamily; pixelSize: 13; letterSpacing: 1 }
                        }
                        Rectangle {
                            anchors { right: parent.right; verticalCenter: parent.verticalCenter }
                            width: badge6Text.implicitWidth + 16; height: 22; radius: 11
                            property bool activeLim: chainView.limiterOn && !chainView.isBypass
                            color: activeLim ? "#2a220a" : "#1f1f22"
                            border.width: 1
                            border.color: activeLim ? "#d4af37" : "#3a3a3e"
                            Text {
                                id: badge6Text
                                anchors.centerIn: parent
                                text: (chainView.limiterOn && !chainView.isBypass) ? "Limiter ON" : "Limiter OFF"
                                color: (chainView.limiterOn && !chainView.isBypass) ? "#d4af37" : "#888888"
                                font { family: panel.fontFamily; pixelSize: 12 }
                            }
                        }
                    }

                    Text {
                        width: parent.width
                        text: (chainView.limiterOn ? "On · 0-THD < 0 dBFS" : "Off") + "  ·  50 ms Crossfade"
                        elide: Text.ElideRight
                        color: "#f2f2f2"
                        font { family: panel.fontFamily; pixelSize: 16; weight: Font.Light }
                    }
                }
            }
        }
    }
        }
    }
    }
}
