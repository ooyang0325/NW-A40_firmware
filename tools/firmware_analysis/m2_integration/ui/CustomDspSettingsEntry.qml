import QtQuick 2.2

DspButton {
    id: entry
    property bool shortcut: false
    property Item overlayHost
    text: "Custom DSP"
    compact: shortcut
    chevron: !shortcut
    detail: shortcut ? "" : !config.ready ? "DSP settings unavailable" :
            (config.isOn("bypass", false) ? "Bypassed" : "Active") + "  ·  " +
            (preset.toLowerCase() === "none" ? "Inline EQ" : preset)
    readonly property string preset: config.value("preset", "none") || "none"

    onClicked: {
        // The list lives inside a clipped Flickable; the overlay must not.
        var host = entry
        while (host.parent)
            host = host.parent
        overlayHost = host
    }
    onVisibleChanged: if (!visible) overlayHost = null

    DspConfig { id: config; polling: entry.visible && !entry.overlayHost }
    Loader {
        parent: entry.overlayHost ? entry.overlayHost : entry
        anchors.fill: parent
        z: 10000
        active: entry.overlayHost !== null
        sourceComponent: CustomDspPanel { onClosed: entry.closePanel() }
    }

    function closePanel() {
        overlayHost = null
        config.refresh()
    }
}
