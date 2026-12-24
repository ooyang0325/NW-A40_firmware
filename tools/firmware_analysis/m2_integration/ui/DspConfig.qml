import QtQuick 2.2

Item {
    id: config

    property bool polling: true
    property int pollInterval: 2000
    property bool ready: false
    property bool busy: false
    property bool reading: false
    property int revision: 0
    property string error: ""
    property string sourceText: ""
    property string cachedText: ""
    property var cachedMap: ({})
    property var presets: []
    property var pending: []
    property string settledText: ""
    readonly property string dataUrl: "file:///data/custom_dsp/custom_dsp.ini"
    readonly property string contentsUrl: "file:///contents/WALKMAN/DSP/custom_dsp.ini"
    readonly property string listUrl: "file:///tmp/custom_dsp_presets.txt"

    function request(method, url, body, done) {
        var xhr = new XMLHttpRequest()
        try {
            xhr.open(method, url, true)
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
        return /^\s*([a-z0-9_]+)\s*[=:]\s*([^#;]*)/i.exec(line)
    }

    function value(key, fallback) {
        if (typeof cachedText !== "undefined" && typeof cachedMap !== "undefined") {
            if (cachedText !== sourceText) {
                var map = {}
                var lines = sourceText.split("\n")
                for (var i = 0; i < lines.length; ++i) {
                    var parts = lineParts(lines[i])
                    if (parts)
                        map[parts[1].toLowerCase()] = parts[2].trim()
                }
                cachedMap = map
                cachedText = sourceText
            }
            return cachedMap.hasOwnProperty(key) ? cachedMap[key] : fallback
        }
        var rawLines = sourceText.split("\n")
        for (var j = rawLines.length - 1; j >= 0; --j) {
            var p = lineParts(rawLines[j])
            if (p && p[1].toLowerCase() === key)
                return p[2].trim()
        }
        return fallback
    }

    function isOn(key, fallback) {
        return /^(on|true|yes|1)$/i.test(value(key, fallback ? "on" : "off"))
    }

    function edit(text, key, value) {
        var eol = text.indexOf("\r\n") >= 0 ? "\r\n" : "\n"
        var lines = text.split(/\r?\n/)
        var out = []
        var found = false
        for (var i = 0; i < lines.length; ++i) {
            var parts = lineParts(lines[i])
            if (parts && parts[1].toLowerCase() === key) {
                if (!found) {
                    var previous = lines[i]
                    var comment = previous.substr(parts[0].length)
                    out.push(key + "=" + value + (comment ? " " + comment : ""))
                    found = true
                }
            } else {
                out.push(lines[i])
            }
        }
        if (!found)
            return text + (text && text.charAt(text.length - 1) !== "\n" ? eol : "") +
                   key + "=" + value + eol
        return out.join(eol)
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
        if (busy || reading || settle.running)
            return
        reading = true
        var current = revision
        readActive(function(url, text, mirror) {
            reading = false
            if (current === revision && text) {
                settledText = text
                if (sourceText !== text)
                    sourceText = text
                ready = true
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
        if (!ready || config.value(key, null) === value)
            return
        ++revision
        error = ""
        pending.push({ key: key, value: value })
        sourceText = edit(sourceText, key, value)
        if (!busy)
            flush()
    }

    function toggle(key, defaultOn) {
        update(key, isOn(key, defaultOn) ? "off" : "on")
    }

    function applyEdits(text, edits) {
        for (var i = 0; i < edits.length; ++i)
            text = edit(text, edits[i].key, edits[i].value)
        return text
    }

    function flush() {
        busy = true
        settle.stop()
        readActive(function(url, latest, mirror) {
            var edits = pending
            pending = []
            if (!latest) {
                error = "Settings are unavailable."
                finish(settledText)
                return
            }
            store(url, applyEdits(latest, edits), function(ok, actual) {
                if (!ok) {
                    error = "Could not save settings. Check the DSP folder."
                    finish(actual || latest)
                } else if (mirror) {
                    request("GET", mirror, null, function(other) {
                        if (!other) {
                            finish(actual)
                            return
                        }
                        store(mirror, applyEdits(other, edits), function(synced) {
                            if (!synced)
                                error = "Saved for playback. The backup could not be updated."
                            finish(actual)
                        })
                    })
                } else {
                    finish(actual)
                }
            })
        })
    }

    function finish(text) {
        settledText = text
        var next = applyEdits(text, pending)
        if (sourceText !== next)
            sourceText = next
        if (pending.length)
            flush()
        else {
            settle.restart()
            busy = false
        }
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
            if (presets.join("\n") !== list.join("\n"))
                presets = list
        })
    }

    Timer { id: settle; interval: 300 }

    Timer {
        interval: config.pollInterval
        running: config.polling && !config.busy && !settle.running
        repeat: true
        triggeredOnStart: true
        onTriggered: config.refresh()
    }
}
