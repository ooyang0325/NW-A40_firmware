import QtQuick 2.3

Item {
    id: config

    property bool polling: true
    property bool ready: false
    property bool busy: false
    property bool reading: false
    property int revision: 0
    property string error: ""
    property string sourceText: ""
    property var presets: []
    readonly property string dataUrl: "file:///data/custom_dsp/custom_dsp.ini"
    readonly property string contentsUrl: "file:///contents/WALKMAN/DSP/custom_dsp.ini"
    readonly property string listUrl: "file:///tmp/custom_dsp_presets.txt"

    function request(method, url, body, done) {
        var xhr = new XMLHttpRequest()
        try {
            xhr.open(method, url)
            xhr.onreadystatechange = function() {
                if (xhr.readyState === XMLHttpRequest.DONE)
                    done(xhr.responseText)
            }
            xhr.send(body)
        } catch (e) {
            done("")
        }
    }

    function lineParts(line) {
        return /^\s*([a-z_]+)\s*[=:]\s*([^#;]*)/i.exec(line)
    }

    function value(key, fallback) {
        var lines = sourceText.split("\n")
        for (var i = lines.length - 1; i >= 0; --i) {
            var parts = lineParts(lines[i])
            if (parts && parts[1].toLowerCase() === key)
                return parts[2].trim()
        }
        return fallback
    }

    function isOn(key, fallback) {
        return /^(on|true|yes|1)$/i.test(value(key, fallback ? "on" : "off"))
    }

    function edit(text, key, value) {
        var eol = text.indexOf("\r\n") >= 0 ? "\r\n" : "\n"
        var lines = text.split(/\r?\n/)
        var found = false
        for (var i = 0; i < lines.length; ++i) {
            var parts = lineParts(lines[i])
            if (parts && parts[1].toLowerCase() === key) {
                var previous = lines[i]
                var comment = previous.substr(parts[0].length)
                lines[i] = key + "=" + value + (comment ? " " + comment : "")
                found = true
            }
        }
        if (!found)
            return text + (text && text.charAt(text.length - 1) !== "\n" ? eol : "") +
                   key + "=" + value + eol
        return lines.join(eol)
    }

    function readActive(done) {
        // The watcher uses the readable media INI first, then the data copy.
        request("GET", contentsUrl, null, function(contents) {
            if (contents)
                done(contentsUrl, contents, dataUrl)
            else
                request("GET", dataUrl, null, function(data) { done(dataUrl, data, "") })
        })
    }

    function refresh() {
        if (busy || reading)
            return
        reading = true
        var current = revision
        readActive(function(url, text, mirror) {
            reading = false
            if (current === revision) {
                sourceText = text
                ready = !!text
            }
        })
    }

    function store(url, text, done) {
        // Qt 5.3 file requests have no HTTP status; verify by reading them back.
        request("PUT", url, text, function() {
            request("GET", url, null, function(actual) { done(actual === text, actual) })
        })
    }

    function update(key, value) {
        change(key, value, false)
    }

    function toggle(key, defaultOn) {
        change(key, defaultOn, true)
    }

    function change(key, value, invert) {
        if (!ready || busy)
            return
        busy = true
        ++revision
        error = ""
        readActive(function(url, latest, mirror) {
            if (!latest) {
                ready = false
                busy = false
                error = "Settings are unavailable."
                return
            }
            sourceText = latest
            var next = invert ? (isOn(key, value) ? "off" : "on") : value
            store(url, edit(latest, key, next), function(ok, actual) {
                sourceText = actual
                ready = !!actual
                if (!ok) {
                    error = "Could not save settings. Check the DSP folder."
                    busy = false
                } else if (mirror) {
                    request("GET", mirror, null, function(other) {
                        if (!other) {
                            busy = false
                            return
                        }
                        store(mirror, edit(other, key, next), function(synced) {
                            if (!synced)
                                error = "Saved for playback. The backup could not be updated."
                            busy = false
                        })
                    })
                } else {
                    busy = false
                }
            })
        })
    }

    function refreshPresets() {
        request("GET", listUrl, null, function(text) {
            var lines = text.split(/\r?\n/)
            var list = []
            for (var i = 0; i < lines.length && list.length < 64; ++i) {
                var name = lines[i]
                if (/\.txt$/i.test(name) && !/[\/\\:;#\x00-\x1f\x7f]/.test(name) &&
                        name.indexOf("..") < 0 && name.charAt(0) !== " ")
                    list.push(name)
            }
            presets = list
        })
    }

    Timer {
        interval: 800
        running: config.polling
        repeat: true
        triggeredOnStart: true
        onTriggered: config.refresh()
    }
}
