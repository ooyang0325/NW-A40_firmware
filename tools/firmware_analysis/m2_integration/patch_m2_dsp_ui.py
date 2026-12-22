#!/usr/bin/env python3
"""Install Custom DSP QML loaders in the NW-A40 A50-port fixed Qt RCC slots."""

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
    patched: str
    compressed: bool


SLOTS = (
    Slot("SoundEnhancementSetting.qml", 0x66EDF0, 1592,
         "3e12c3f8f277301b061681bcb492896ba2338821972a5cda3ebb85341c7d8d1f",
         "6053393aa7d8cfa93aab36467f7ccb6a6112e5f52f3d7c60e9962beb61ab6b5d", True),
    Slot("PlayerWindow.qml", 0x5E3108, 2357,
         "31d8d549dcff2c47826d86509cf6945fc97b99639794f7d461ecbad6ea0bb32b",
         "945fc8484384977e9faadb5e6a9dba00234be5f9afbdbe0760afa289e22d7146", False),
    Slot("PlayerWindowForSimpleMode.qml", 0x5E2D0C, 1016,
         "ba6c815f1b47b07a6f5d554d1749f97d291b12fbb2a8c92c12d8592372ea464a",
         "2a143bc69b92caa6c7a41b2e2209db835cf9c0293c2257c7d7bcf3ed5aa6fdd4", True),
)

ENTRY = f'Loader {{ source: "{UI_URL}CustomDspSettingsEntry.qml" }}'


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
    if not 0 < raw_size <= 16384:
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
    else:
        simple = name == "PlayerWindowForSimpleMode.qml"
        top = 33 if simple else 6
        visible = "visible: !header_blind.is_bliding; " if simple else ""
        quick = (f'Loader {{ width: 62; height: 48; z: 1; {visible}'
                 f'anchors {{ top: header.bottom; left: parent.left; topMargin: {top}; leftMargin: 5 }}\n'
                 f'source: "{UI_URL}CustomDspQuickToggle.qml" }}')
        text = text.rstrip()
        if not text.endswith("}") or text.count("id: header\n") != 1:
            raise ValueError(f"{name}: expected one playback header and a root closing brace")
        text = text[:-1] + quick + "\n}\n"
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
            raise ValueError(f"{slot.name}: incompatible original QML")
        if struct.unpack_from(">I", data, slot.offset)[0] != slot.size:
            raise ValueError(f"{slot.name}: unexpected original RCC slot size")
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
    print(f"Verified {len(data)} bytes; ELF offsets unchanged.")


if __name__ == "__main__":
    main()
