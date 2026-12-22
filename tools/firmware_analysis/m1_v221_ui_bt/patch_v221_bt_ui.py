#!/usr/bin/env python3
"""Offline v2.21 Bluetooth UI/DSP patches. Never modifies an input."""
import argparse
import hashlib
import json
import struct
import zlib
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
DEFAULT = ROOT / "extracted/mrw_a50_port/rootfs_system"
UI = "HgrmMediaPlayerApp"
EFFECT = "libEffectCtrlDmp.so"
TX = "libBtTransmitterService.so"
MW = "libBtMw.so"
SOUND = "libSoundServiceFw.so"
V220_UI = "6d59db5b2ea80a20289b15bd0e731373584df072d6d1bc1332518b5d9bb1de19"
V220_SOUND = "50b275d74958c5a0b2a37cfe079b2e0a7803a65a6b17e07a81de195522d85d19"
V220_TX = "bdb2bcc07698e9e6d99608a0fca2ef42ccc009cea2134ee345d1566798a0ac0e"
V220_MW = "4ae38c0ea6ba1a66914f4458aa03b93249e7a3c175a20bf8f6e80645868ca05d"
EFFECT_HASH = "d0c797c96479fb2272ffe009edbee037a747a8302557ca5a079297a4b599f45e"
EFFECT_BASE = "83b1b1e87d434a0af640f1407dedf207bf10de4bea1a3c1243d61937f637f402"
UI_BASE = "060113187ae47c839af6b2388d286bae46f411ffe8721f15a48424cf204725dc"
TX_BASE = "2f445f6eae07ca448e74a4018fb25ea5805f35d0a8fe59a4bd5761deb33a8768"
MW_BASE = "4d07f1c1080135253be96868a25ae7e6ae7694d73999a0a424d45f8081e1ef2e"
QM_HASHES = {
    "de_DE": "5ca940d7f35f6ec25bf449d3607682b2b3e7a10647576dbd2a10af7a3048e1c5",
    "en_US": "bf411aaa0fd1e5848712a934c679f072adc9259de2083b4bee3e6e4a8ac3a46d",
    "es_ES": "faf38266efe1dfb1139ef9307a718311102e0fb0eb67acd406a15a9cb1a223c9",
    "fr_FR": "bd470c1fb675635585b45b76f7bedcd68d51c1662de4831ba695c79bef53cdfe",
    "it_IT": "c09beb1eac11a46f60f73423bf32fa2b4f82715cd0a3f6577eee14a68b42e172",
    "ja_JP": "5a0f95b7d2659b905cd7fea89ca8776536b64c5c23f518e779e8118efa76b695",
    "ko_KR": "5672b55de58e45d66c8e46d817f4025d32a7423d6804fbfdbedd2d4424807077",
    "pl_PL": "5c2fd95897d49c6c9aa4d121aef68f0d90bebc1062cb429ea066d904ef685d96",
    "pr_PR": "01fd50b02504c7c796b654e5f1ca44530e7fa578c120e83f840c8498cad79585",
    "ru_RU": "814c6cfe2136095691e4d271b07288411c6d87624408aea83a16cf7b1051233a",
    "tr_TR": "31d1622a0e6bc5b99f829a9a98685214607392c6a050e02f4dd62b5a605a0dd2",
    "zh_CN": "f1ee8ec716ddd30c4d23ecd11d48813a241be2bc0b22912106074f7eacd12b72",
    "zh_HK": "5459d397153601b9119ded531caeb8dc31b0da9bb873f2df7fbd6053222df90f",
}


@dataclass(frozen=True)
class Patch:
    offset: int
    old: bytes
    new: bytes
    label: str


def p(offset, old, new, label):
    return Patch(offset, bytes.fromhex(old), bytes.fromhex(new), label)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def locate(root, name):
    direct = root / name
    if direct.is_file():
        return direct
    for sub in ("vendor/sony/bin", "vendor/sony/lib", "vendor/sony/translations", "lib"):
        candidate = root / sub / name
        if candidate.is_file():
            return candidate
    matches = sorted(root.rglob(name))
    if len(matches) == 1:
        return matches[0]
    raise FileNotFoundError(f"{name}: expected one file under {root}, found {len(matches)}")


def check(data, name):
    expected = {UI: {UI_BASE, V220_UI}, EFFECT: {EFFECT_BASE, EFFECT_HASH}, TX: {TX_BASE, V220_TX},
                MW: {MW_BASE, V220_MW}, SOUND: {V220_SOUND}}.get(name)
    if name.startswith("HgrmMediaPlayerApp_") and name.endswith(".qm"):
        expected = {QM_HASHES[name[len("HgrmMediaPlayerApp_"):-3]]}
    if expected is None or sha(data) not in expected:
        raise ValueError(f"{name}: unexpected SHA-256 {sha(data)}")
    if name.endswith(".so") or name == UI:
        if data[:7] != b"\x7fELF\x01\x01\x01" or struct.unpack_from("<H", data, 18)[0] != 40:
            raise ValueError(f"{name}: not ARM ELF32")


def patch(data, name, changes):
    output = bytearray(data)
    for x in changes:
        if len(x.old) != len(x.new):
            raise ValueError(f"{name}: size-changing patch {x.label}")
        current = bytes(output[x.offset:x.offset + len(x.old)])
        if current != x.old:
            raise ValueError(f"{name}: {x.label} @0x{x.offset:x}: expected {x.old.hex()}, got {current.hex()}")
        output[x.offset:x.offset + len(x.old)] = x.new
    return bytes(output)


def qm_messages(data):
    if data[:16] != bytes.fromhex("3cb86418caef9c95cd211cbf60a1bddd"):
        raise ValueError("invalid QM magic")
    if data[0x214d] != 0x69:
        raise ValueError("unexpected QM message section")
    pos = 0x2152
    end = pos + struct.unpack_from(">I", data, 0x214e)[0]
    if end > len(data):
        raise ValueError("QM message section exceeds file")
    while pos < end:
        fields = {}
        while pos < end and data[pos] != 1:
            tag = data[pos]
            size = struct.unpack_from(">I", data, pos + 1)[0]
            pos += 5
            if size == 0xffffffff:
                size = 0
            if pos + size > end:
                raise ValueError("invalid QM message length")
            fields[tag] = (pos, data[pos:pos + size])
            pos += size
        if pos >= end:
            break
        pos += 1
        yield fields


def label_patch(data, name):
    changes = []
    for fields in qm_messages(data):
        if fields.get(6, (0, b""))[1] != b"230013":
            continue
        context = fields.get(7, (0, b""))[1]
        if context not in (b"QObject", b"dmpapp::AudioConnectSettingViewModel"):
            continue
        off, old = fields[3]
        capacity = len(old) // 2
        text = "LDAC HQ (990kbps)" if capacity >= 17 else "LDAC HQ 990" if capacity >= 11 else "LDAC HQ"
        if len(text) > capacity:
            raise ValueError(f"{name}: LDAC label capacity {capacity}")
        encoded = text.encode("utf-16be") + b"\x00 " * (capacity - len(text))
        if len(encoded) != len(old):
            raise ValueError("QM padding mismatch")
        changes.append(Patch(off, old, encoded, f"{context.decode()}: 230013 HQ label"))
    if len(changes) != 2:
        raise ValueError(f"{name}: expected two 230013 contexts, got {len(changes)}")
    return patch(data, name, changes), changes


INFO_HEADER = 0x690ce7
INFO_ZLIB = 0x690cef
INFO_END = 0x6913e6

INFO_VIEW = '''import QtQuick 2.3
import "qrc:/parts"
import "qrc:/components"

Rectangle {
    id: base
    color: "black"
    anchors.fill: parent
    property var infomation
    property string connectionStatus
    property string audioStatus
    property string liveAudio
    property bool reading

    function readStatus() {
        var root = base
        while (root.parent)
            root = root.parent
        var status = "", audio = ""
        var items = [root]
        while (items.length && (!status || !audio)) {
            var item = items.pop()
            if (!status && typeof item.btStatusInfo === "string")
                status = item.btStatusInfo
            if (!audio && item.output_device_id === 4)
                audio = item.output_info_text_bt_audio || item.bt_quality_string || ""
            for (var i = 0; i < item.children.length; ++i)
                items.push(item.children[i])
        }
        connectionStatus = status
        audioStatus = audio
        if (reading) return
        var xhr = new XMLHttpRequest()
        xhr.open("GET", "file:///tmp/v221_bt_info.json", true)
        reading = true
        xhr.onreadystatechange = function() {
            if (xhr.readyState !== 4) return
            reading = false
            liveAudio = ""
            if (!base.visible || (xhr.status !== 0 && xhr.status !== 200)) return
            try {
                var s = JSON.parse(xhr.responseText)
                if (s.active === false) liveAudio = "Idle / Not playing"
                else if (s.active === true && Math.abs(Date.now() - s.updated_ms) < 5000) {
                    if (s.codec === "A2DP" && audioStatus) liveAudio = audioStatus
                    else liveAudio = (s.codec === "A2DP" ? "Active" : s.codec) +
                        (s.sample_rate > 0 ? " " + (s.sample_rate / 1000).toFixed(1) + " kHz" : "") +
                        (s.channels > 0 ? " / " + s.channels + "ch" : "")
                }
            } catch (e) {}
        }
        xhr.send()
    }

    Timer {
        interval: 1500
        running: base.visible
        repeat: true
        triggeredOnStart: true
        onTriggered: base.readStatus()
    }
    ScreenTitleArea {
        id: titleArea
        titleText: qsTr("230004") + viewstyle.empty_string
        visibleMusicLibraryTopicon: false
    }
    Flickable {
        id: list
        anchors { top: titleArea.bottom; left: parent.left; right: parent.right; bottom: parent.bottom }
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        contentWidth: width
        contentHeight: rows.height + 24
        Column {
            id: rows
            x: 20; y: 12; width: list.width - 40
            spacing: 24
            Repeater {
                model: ["Connection status", "Bluetooth audio"]
                Column {
                    property int rowIndex: index
                    width: rows.width
                    SCmnLabel {
                        text: modelData
                        color: viewstyle.textcolor.L2
                        font.pixelSize: viewstyle.textsize.S
                    }
                    SCmnLabel {
                        width: parent.width
                        text: parent.rowIndex === 0 ? (base.connectionStatus || "Unavailable") :
                              (base.liveAudio || base.audioStatus || "Idle / Not playing")
                        wrapMode: Text.Wrap
                        color: viewstyle.textcolor.L1
                        font.pixelSize: viewstyle.textsize.L
                    }
                }
            }
            Repeater {
                model: base.infomation
                Column {
                    property var entries: modelData
                    width: rows.width
                    Repeater {
                        model: parent.entries
                        SCmnLabel {
                            width: rows.width
                            text: modelData
                            wrapMode: Text.Wrap
                            color: index ? viewstyle.textcolor.L1 : viewstyle.textcolor.L2
                            font.pixelSize: index ? viewstyle.textsize.L : viewstyle.textsize.S
                        }
                    }
                }
            }
        }
    }
    SCmnScrollIndicator {
        anchors { top: list.top; bottom: list.bottom; right: list.right; rightMargin: 4 }
        flickable: list
    }
}
'''


def info_qml(data):
    size = struct.unpack_from(">I", data, INFO_HEADER)[0]
    raw_size = struct.unpack_from(">I", data, INFO_HEADER + 4)[0]
    if size != 1787 or raw_size != 7423:
        raise ValueError("Bluetooth Information RCC header changed")
    obj = zlib.decompressobj()
    raw = obj.decompress(data[INFO_ZLIB:INFO_END])
    if not obj.eof or obj.unused_data or len(raw) != raw_size:
        raise ValueError("Bluetooth Information RCC payload changed")
    return raw.decode("utf-8")


def info_patch(data):
    qml = info_qml(data)
    if "Copyright 2015-2016 Sony Corporation" not in qml:
        raise ValueError("Bluetooth Information QML copyright precondition failed")
    header, _ = qml.split("\nimport ", 1)
    if "property var infomation" not in qml or 'titleText: qsTr("230004")' not in qml:
        raise ValueError("Bluetooth Information QML interface changed")
    encoded = (header + "\n" + INFO_VIEW).encode()
    compressed = zlib.compress(encoded, 9)
    if len(compressed) > INFO_END - INFO_ZLIB:
        raise ValueError("Bluetooth Information QML exceeds fixed RCC slot")
    changes = (
        Patch(INFO_HEADER, data[INFO_HEADER:INFO_HEADER + 8],
              struct.pack(">II", len(compressed) + 4, len(encoded)), "RCC compressed/uncompressed lengths"),
        Patch(INFO_ZLIB, data[INFO_ZLIB:INFO_END],
              compressed.ljust(INFO_END - INFO_ZLIB, b"\0"), "Bluetooth Information live rows QML"),
    )
    return patch(data, UI, changes), changes


def ldac_changes(data, name):
    if name == TX:
        if sha(data) == V220_TX:
            return (p(0x1c0f4, "01000000", "00000000", "service 1 -> internal HQ 0"),
                    p(0x1c0f8, "01000000", "02000000", "service 2 -> internal MQ 2"))
        return ()
    if name == MW and sha(data) == V220_MW:
        return (p(0x17014, "0463", "0163", "middleware default -> internal HQ 0"),)
    return ()


def effect_changes(data):
    offset = 0x1065c if sha(data) == EFFECT_HASH else 0x10508
    return (p(offset, "94f8a600", "012000bf", "IsBtAudioSoundEffectOn: return true"),)


def select(flags):
    if not flags:
        return ("bt-effect-on", "ldac-toggle", "bt-info")
    bad = set(flags) - {"bt-effect-on", "ldac-toggle", "bt-info"}
    if bad:
        raise ValueError(f"unknown flags: {sorted(bad)}")
    return tuple(flags)


def run(root, output, flags, image=None):
    flags = select(flags)
    if output.resolve() == root.resolve():
        raise ValueError("output must differ from input root")
    fs = None
    if image:
        from dissect.extfs import ExtFS
        fs = ExtFS(image.open("rb"))
    def read(name):
        if fs:
            folder = "bin" if name == UI else "translations" if name.endswith(".qm") else "lib"
            return fs.get(f"/vendor/sony/{folder}/{name}").open().read()
        return locate(root, name).read_bytes()
    prepared = {}
    def add(name, data, changes):
        if changes:
            prepared[name] = (data, patch(data, name, changes), changes)
    if "bt-effect-on" in flags:
        data = read(EFFECT); check(data, EFFECT); add(EFFECT, data, effect_changes(data))
    if "ldac-toggle" in flags:
        for name in (TX, MW):
            data = read(name); check(data, name); add(name, data, ldac_changes(data, name))
        for locale in QM_HASHES:
            name = f"HgrmMediaPlayerApp_{locale}.qm"
            data = read(name); check(data, name)
            out, changes = label_patch(data, name)
            prepared[name] = (data, out, changes)
    if "bt-info" in flags:
        data = read(UI); check(data, UI); out, changes = info_patch(data)
        prepared[UI] = (data, out, changes)
    output.mkdir(parents=True, exist_ok=True)
    manifest = {"schema": 1, "flags": list(flags), "files": {}}
    for name, (data, out, changes) in prepared.items():
        target = output / name
        if not image and target.resolve() == locate(root, name).resolve():
            raise ValueError("output would mutate an input")
        target.write_bytes(out)
        manifest["files"][name] = {"input_sha256": sha(data), "output_sha256": sha(out),
            "size": len(out), "patches": [{"offset": hex(x.offset), "old": x.old.hex(),
            "new": x.new.hex(), "label": x.label} for x in changes]}
    (output / "manifest.json").write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    return manifest


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--input-dir", type=Path, default=DEFAULT)
    ap.add_argument("--image", type=Path)
    ap.add_argument("--output-dir", type=Path, required=True)
    ap.add_argument("--bt-effect-on", action="store_true")
    ap.add_argument("--ldac-toggle", action="store_true")
    ap.add_argument("--bt-info", action="store_true")
    args = ap.parse_args()
    flags = [k for k in ("bt-effect-on", "ldac-toggle", "bt-info") if getattr(args, k.replace("-", "_"))]
    try:
        run(args.input_dir.resolve(), args.output_dir.resolve(), flags, args.image)
    except (ValueError, OSError) as e:
        ap.exit(1, f"error: {e}\n")


if __name__ == "__main__":
    main()
