#!/usr/bin/env python3
"""Install Custom DSP QML loaders in the NW-A40 A50-port fixed Qt RCC slots."""

from __future__ import annotations

import argparse
import hashlib
import os
import re
import struct
import zlib
from dataclasses import dataclass
from pathlib import Path

UI_URL = "file:///system/vendor/sony/custom_dsp_ui/"


@dataclass(frozen=True)
class Slot:
    name: str
    offset: int
    size: int
    original: str
    patched: str | None
    compressed: bool


SLOTS = (
    Slot("SoundEnhancementSetting.qml", 0x66EDF0, 1592,
         "3e12c3f8f277301b061681bcb492896ba2338821972a5cda3ebb85341c7d8d1f",
         "3cb7418076e399ba86c492d7e8ecd94d687561df61d0a66bbe6ab5e2d4f85e3f", True),
    Slot("SettingTop.qml", 0x649C04, 4855,
         "cb0dd8ce10a7b07cd334fecee49b8333d42990f1b604eb14429bd98cbcc904ed",
         "d3f3eaedc8ec1238de22e08cdd3bc12326e519a42446bd0609bd7bac21dd793b", True),
    Slot("SoundSettingHeader.qml", 0x6713CB, 1730,
         "bcedaba989e128c4bb927cf55d1b5a6978d096f435d0d78fd82df5c2a2c64643",
         "5d9b42b3bdb743dddd2ca946eb67566c189dce7b2b49bf89faa9cdb1a1a3458d", False),
    Slot("MusicPlayerDefault.qml", 0x634B82, 2795,
         "70490789efa925a94aa3a4a1cba07dc6f4c2e654f2a34193db2dd57344284f8b",
         "5f842b02d13b2c4faa9b9bc3913534a43006fe5dd0307ba81747b873be895dfc", False),
    Slot("MusicPlayerDefaultForSimpleMode.qml", 0x635671, 2353,
         "e5c64f8b2cc20057eda253490deb34936ea2a4899c0221ed534238ccc2cefd6e",
         "c102f0455511d7848ff98376a5ee5520cc244e4372cf3f7f8a713f27226a23c1", True),
    Slot("DcPhaseLinearizer.qml", 0x671A91, 1969,
         "3f243690443c3963f4ca9eccc7a0e9c2affd466efbc5ead7a9d6231f3499bf54",
         "8f2e15966b30a5c1d2293e48ae0f30710b3f6c6c1e1606c8a96a168c0bc7ca72", True),
    # Refuse v2.30's shell-wide loaders even if the other slots look pristine.
    Slot("PlayerWindow.qml", 0x5E3108, 2357,
         "31d8d549dcff2c47826d86509cf6945fc97b99639794f7d461ecbad6ea0bb32b",
         None, False),
    Slot("PlayerWindowForSimpleMode.qml", 0x5E2D0C, 1016,
         "ba6c815f1b47b07a6f5d554d1749f97d291b12fbb2a8c92c12d8592372ea464a",
         None, True),
)

@dataclass(frozen=True)
class BytePatch:
    name: str
    offset: int
    context_offset: int
    context: bytes
    original: bytes
    patched: bytes


BYTE_PATCHES = (
    # Allow entering USB DAC (ToDac) while Bluetooth audio is connected.
    BytePatch(
        "ToDac BT unlock",
        0x2A3CB4,
        0x2A3CAE,
        bytes.fromhex("04003100a700"),
        bytes.fromhex("1d01"),
        bytes.fromhex("0400"),
    ),
    # Keep AudioAnalyzer (level meter / spectrum / VU meter) active during BT audio (dev 4).
    BytePatch(
        "AudioAnalyzer OnOutputChanged BT unlock",
        0x29199C,
        0x29199A,
        bytes.fromhex("0338"),
        bytes.fromhex("0228"),
        bytes.fromhex("0128"),
    ),
    BytePatch(
        "AudioAnalyzer Start BT unlock",
        0x291BD0,
        0x291BCE,
        bytes.fromhex("0338"),
        bytes.fromhex("0228"),
        bytes.fromhex("0128"),
    ),
    BytePatch(
        "PlayerDisplaySwitch BT unlock",
        0x2AA434,
        0x2AA432,
        bytes.fromhex("c11e"),
        bytes.fromhex("0129"),
        bytes.fromhex("0029"),
    ),
    # Unlock hidden DC Phase Linearizer Type C (engine types 7/8/9, UI indices 6/7/8).
    BytePatch(
        "DcPhaseLinearizer type index range 5->8",
        0x2FCF3A,
        0x2FCF36,
        bytes.fromhex("04462048"),
        bytes.fromhex("0529"),
        bytes.fromhex("0829"),
    ),
    BytePatch(
        "DcPhaseLinearizer type switch tbb->add1",
        0x2FCF4C,
        0x2FCF48,
        bytes.fromhex("019006d8"),
        bytes.fromhex("dfe801f0"),
        bytes.fromhex("481c0fe0"),
    ),
    BytePatch(
        "DcPhaseLinearizer selection check 5->8",
        0x2FCFE2,
        0x2FCFDE,
        bytes.fromhex("b4ff461e"),
        bytes.fromhex("052e"),
        bytes.fromhex("082e"),
    ),
)

ENTRY_URL = f'"{UI_URL}CustomDspSettingsEntry.qml"'
ENTRY = (
    'Item { width: 480; height: 84\n'
    f'Loader {{ anchors.fill: parent; source: {ENTRY_URL} }}\n'
    'Image { anchors.bottom: parent.bottom; source: "qrc:/assets/images/separator_sub2.png" }\n'
    '}'
)
QUICK_URL = f'"{UI_URL}CustomDspQuickToggle.qml"'


def decode_slot(data, slot):
    offset = slot.offset
    if offset + 4 + slot.size > len(data):
        raise ValueError(f"{slot.name}: truncated RCC slot")
    length = struct.unpack_from(">I", data, offset)[0]
    if length <= (4 if slot.compressed else 0) or length > slot.size:
        raise ValueError(f"{slot.name}: invalid RCC size {length}")
    body = data[offset + 4:offset + 4 + length]
    if not slot.compressed:
        return body
    raw_size = struct.unpack_from(">I", body)[0]
    if not 0 < raw_size <= 65536:
        raise ValueError(f"{slot.name}: invalid raw QML size {raw_size}")
    try:
        decoder = zlib.decompressobj()
        raw = decoder.decompress(body[4:], raw_size + 1)
    except zlib.error as exc:
        raise ValueError(f"{slot.name}: invalid RCC zlib stream") from exc
    if not decoder.eof or decoder.unused_data or len(raw) != raw_size:
        raise ValueError(f"{slot.name}: inconsistent RCC zlib stream")
    return raw


def replace_once(text, before, after):
    if text.count(before) != 1:
        raise ValueError(f"QML patch anchor is not unique: {before!r}")
    return text.replace(before, after, 1)


def inject(source, name):
    text = source.decode("utf-8")
    if name == "SoundEnhancementSetting.qml":
        anchor = "id: soundEnhancementSettingItems"
        text = replace_once(text, anchor, anchor + "\n" + ENTRY)
        text = replace_once(text,
                            "height: (flickableAreaMaxHeight <= soundEnhancementSettingItems.height) ? flickableAreaMaxHeight : soundEnhancementSettingItems.height",
                            "height: Math.min(Math.max(0, base.height - y), soundEnhancementSettingItems.height)\n        clip: true")
    elif name == "SettingTop.qml":
        text = replace_once(
            text,
            "            // Bluetooth設定\n            SettingItemCategory {\n                visible: isNotSettingForDac\n",
            "            // Bluetooth設定\n            SettingItemCategory {\n",
        )
    elif name == "SoundSettingHeader.qml":
        text = replace_once(text, "    id: base\n", "    id: base\n    z: 10\n")
        text = replace_once(text, "        readonly property int titleRightMargin: 88\n", "")
        text = replace_once(text, "right: parent.left; rightMargin: p.titleRightMargin;",
                            "right: dspEntry.left; rightMargin: 8;")
        text = replace_once(text, "id: title\n", "id: title\n        elide: Text.ElideRight\n")
        anchor = "    states: ["
        # The two-pixel separator starts at y=88 in the stock 90-pixel header.
        text = replace_once(text, anchor,
                            '    Loader { id: dspEntry; x: 240; width: 148; height: 54\n'
                            '        y: (main_separator.y - height) / 2; clip: true\n'
                            f'        source: {ENTRY_URL}; onLoaded: item.shortcut = true }}\n{anchor}')
    elif name == "MusicPlayerDefault.qml":
        anchor = "    PlayerMetaDataArea {"
        text = replace_once(text, anchor,
                            '    Loader { width: (musicPlayerDefault.width - p.coverArtDimension) / 2; height: 44\n'
                            f'        active: musicPlayerDefault.is_activated; source: {QUICK_URL} }}\n'
                            + anchor)
    elif name == "MusicPlayerDefaultForSimpleMode.qml":
        start = text.index("    id: sound_quality_info")
        end = text.index("    sound_quality_text:", start)
        strip = text[start:end]
        text = replace_once(text, strip, strip.replace("width: 440", "width: 412")
                            .replace("leftMargin: 20", "leftMargin: 48"))
        anchor = "  PlayerMetaDataAreaForSimpleMode"
        text = replace_once(text, anchor,
                            '  Loader { active: base.is_activated\n'
                            '    y: output_audio_info.visible ? p.cover_art_top_margin_in_output_audio_connect : 0\n'
                            '    width: output_audio_info.visible ? (base.width - p.cover_art_dimension_in_output_audio_connect) / 2 : 48\n'
                            '    height: output_audio_info.visible ? 44 : p.cover_art_top_margin\n'
                            f'    source: {QUICK_URL} }}\n' + anchor)
    elif name == "DcPhaseLinearizer.qml":
        text = replace_once(
            text,
            "        property int fade_duration: 100\n",
            "        property int fade_duration: 100\n"
            "        property int ci: -1\n"
            "        function tl(i){var s=qsTranslate(\"QObject\",\"02009\"+(i<6?3+i:i));return i<6?s:s.replace(\"B\",\"C\")}\n"
            "        function sy(){var cur=ci>=6?tl(ci):base.dc_phase_linearizer_type_name;cl.clear();"
            "for(var i=0;i<9;++i){var s=tl(i);cl.append({item_id:\"\"+i,label:s,isChecked:s===cur})}}\n",
        )
        text = replace_once(
            text,
            "    onUsb_connectChanged: {\n",
            "    ListModel{id:cl}\n"
            "    Component.onCompleted:p.sy()\n"
            "    onDc_phase_linearizer_type_nameChanged:p.sy()\n"
            "    onUsb_connectChanged: {\n",
        )
        text = replace_once(
            text,
            "        listData: dc_phase_linearizer_type_list\n"
            "        currentText: base.dc_phase_linearizer_type_name\n",
            "        listData: cl\n"
            "        currentText: p.ci>=6?p.tl(p.ci):(base.dc_phase_linearizer_type_name||p.tl(6).replace(\" LOW\",\"\"))\n",
        )
        text = replace_once(
            text,
            "        onSelected: dcPhaseLinearizerTypeNameChange((parseInt)(item_id))\n",
            "        onSelected: {var i=parseInt(item_id);p.ci=i>=6&&i<=8?i:-1;dcPhaseLinearizerTypeNameChange(i);p.sy()}\n",
        )
        prefix, body = text.split("\nimport ", 1)
        body = re.sub(r"/\*.*?\*/", "", body, flags=re.DOTALL)
        body = re.sub(r"(?m)(?:^[ \t]*//[^\n]*|[ \t]+//[^\n]*)", "", body)
        body = "\n".join(line.strip() for line in body.split("\n") if line.strip())
        return (prefix + "\nimport " + body).encode("utf-8")
    else:
        raise ValueError(f"Unknown QML patch target: {name}")
    # Keep the original copyright header; discard standalone comments and
    # indentation from these fingerprinted inputs to reclaim the RCC capacity.
    prefix, body = text.split("\nimport ", 1)
    body = re.sub(r"(?m)^[ \t]*//[^\n]*\n|^[ \t]*/\*\*.*?\*/[ \t]*\n",
                  "", body, flags=re.DOTALL)
    body = "\n".join(line.lstrip(" \t") for line in body.split("\n"))
    return (prefix + "\nimport " + body).encode("utf-8")


def patch_player(data):
    if len(data) < 20 or data[:7] != b"\x7fELF\x01\x01\x01" or data[18:20] != b"\x28\x00":
        raise ValueError("player is not a little-endian ARM ELF32")
    output = bytearray(data)
    states = []
    for slot in SLOTS:
        source = decode_slot(data, slot)
        fingerprint = hashlib.sha256(source).hexdigest()
        if fingerprint == slot.patched:
            states.append("patched")
            continue
        if fingerprint != slot.original:
            raise ValueError(f"{slot.name}: incompatible original QML; start from its original backup")
        if struct.unpack_from(">I", data, slot.offset)[0] != slot.size:
            raise ValueError(f"{slot.name}: unexpected original RCC slot size")
        if slot.patched is None:
            continue
        raw = inject(source, slot.name)
        body = (struct.pack(">I", len(raw)) + zlib.compress(raw, 9)
                if slot.compressed else raw)
        if len(body) > slot.size:
            raise ValueError(f"{slot.name}: patched QML needs {len(body)} of {slot.size} bytes")
        if not slot.compressed:
            body = body.ljust(slot.size, b" ")
            raw = body
        if hashlib.sha256(raw).hexdigest() != slot.patched:
            raise ValueError(f"{slot.name}: unexpected patched QML fingerprint")
        start = slot.offset
        output[start:start + 4 + slot.size] = (
            struct.pack(">I", len(body)) + body.ljust(slot.size, b"\0"))
        if decode_slot(output, slot) != raw:
            raise ValueError(f"{slot.name}: RCC verification failed")
        states.append("original")
    for bp in BYTE_PATCHES:
        end = bp.offset + len(bp.original)
        ctx_end = bp.context_offset + len(bp.context)
        if bp.context_offset < 0 or end > len(data) or ctx_end > len(data):
            raise ValueError(f"{bp.name}: truncated player binary")
        if data[bp.context_offset:ctx_end] != bp.context:
            raise ValueError(f"{bp.name}: unexpected context bytes at 0x{bp.context_offset:x}")
        current = bytes(data[bp.offset:end])
        if current == bp.patched:
            states.append("patched")
        elif current == bp.original:
            output[bp.offset:end] = bp.patched
            states.append("original")
        else:
            raise ValueError(f"{bp.name}: unexpected bytes {current.hex()} at 0x{bp.offset:x}")
    if len(set(states)) != 1:
        raise ValueError("player has a partial Custom DSP patch; start from its original backup")
    if len(output) != len(data):
        raise ValueError("player size changed")
    return bytes(output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    try:
        if (args.input.resolve() == args.output.resolve() or
                (args.output.exists() and os.path.samefile(args.input, args.output))):
            raise ValueError("output must not alias the original player")
        data = patch_player(args.input.read_bytes())
        args.output.write_bytes(data)
    except (OSError, ValueError) as exc:
        parser.exit(1, f"error: {exc}\n")
    for slot in SLOTS:
        actual = struct.unpack_from(">I", data, slot.offset)[0]
        print(f"{slot.name}: {actual}/{slot.size} RCC bytes ({'zlib' if slot.compressed else 'raw'})")
    for bp in BYTE_PATCHES:
        print(f"{bp.name}: {bp.patched.hex()} @ 0x{bp.offset:x}")
    print(f"Verified {len(data)} bytes; ELF offsets unchanged.")


if __name__ == "__main__":
    main()
