import QtQuick 2.2

DspButton {
    id: entry
    property Item overlayHost
    property bool shortcut: false
    text: "Custom DSP"
    compact: shortcut
    chevron: !shortcut
    divider: false
    detail: shortcut ? "" : !settings.ready ? "DSP settings unavailable" :
            (settings.isOn("bypass", false) ? "Bypassed" : "Active") + "  ·  " +
            (preset.toLowerCase() === "none" ? "Inline EQ" : preset)
    readonly property string preset: settings.value("preset", "none") || "none"

    onClicked: {
        // The list lives inside a clipped Flickable; the overlay must not.
        var host = entry
        while (host.parent)
            host = host.parent
        overlayHost = host
    }
    onVisibleChanged: if (!visible) overlayHost = null

    DspConfig { id: settings; polling: entry.visible; pollInterval: entry.overlayHost !== null ? 1200 : 2500 }
    Loader {
        parent: entry.overlayHost ? entry.overlayHost : entry
        anchors.fill: parent
        z: 10000
        active: entry.overlayHost !== null
        sourceComponent: CustomDspPanel {
            config: settings
            onClosed: entry.overlayHost = null
        }
    }
}
