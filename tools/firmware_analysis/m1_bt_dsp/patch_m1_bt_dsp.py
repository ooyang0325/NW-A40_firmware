#!/usr/bin/env python3
"""Offline, precondition-checked Milestone 1 firmware patcher."""
import argparse
import hashlib
import json
import struct
from dataclasses import dataclass
from pathlib import Path


ROOT = Path(__file__).resolve().parents[3]
DEFAULT_ROOT = ROOT / "extracted" / "mrw_a50_port" / "rootfs_system"
SOUND = "libSoundServiceFw.so"
TX = "libBtTransmitterService.so"
MW = "libBtMw.so"
AAC = "libFraunhoferAAC.so"


@dataclass(frozen=True)
class Patch:
    offset: int
    old: bytes
    new: bytes
    label: str


def p(offset, old, new, label):
    return Patch(offset, bytes.fromhex(old), bytes.fromhex(new), label)


V211 = (
    p(0x70148, "b4402c00", "c4402c00", "FilterChain slot 5: eq10band"),
    p(0x7014c, "96402c00", "c6402c00", "FilterChain slot 6: eqtone"),
    p(0x11c34c, "4d68", "37e0", "Eq10band map bypass"),
    p(0x11c3cc, "022808bf", "032818bf", "Eq10band UsingEq != 3"),
    p(0x11cc38, "80b56f46", "01207047", "Eq10band IsAdaptedDevice"),
)

BASE = {
    SOUND: "ad2dbc8a3a7eb3c1064b7a7fd52221e1b5f23104796b934278cd4bb8a5ef2cf0",
    TX: "2f445f6eae07ca448e74a4018fb25ea5805f35d0a8fe59a4bd5761deb33a8768",
    MW: "4d07f1c1080135253be96868a25ae7e6ae7694d73999a0a424d45f8081e1ef2e",
    AAC: "b1c5ec9fb761e3b20ea11363334b58188946374a1c643060ac2dcf255db83f6e",
}

V211_HASH = "398a2f36f72278e10c768a0ccb5858c15ab6ab240386c1c6461e938ba2d9ff11"

PATCHES = {
    "bt-dsp": {
        SOUND: (
            p(0x1069b2, "487f", "0120", "FilterInConfig::OutputToProcess: output 5 override"),
            p(0x106a06, "487f", "0120", "FilterInConfig::AllowToProcess: output 5 override"),
            p(0x1182aa, "4d68", "3ae0", "DcPhaseLinearizer::UpdateProcCond: bypass map"),
            p(0x118694, "80b56f46", "01207047", "DcPhaseLinearizer::IsAdaptedDevice: true"),
            p(0x1236a0, "4d68", "35e0", "EqTone::UpdateProcCond: bypass map"),
            p(0x124a2c, "80b56f46", "01207047", "EqTone::IsAdaptedDevice: true"),
        ),
    },
    "ldac-hq": {
        TX: (
            p(0x1c0f4, "00000000", "01000000", "LDAC service mode 1 -> internal quality 1"),
            p(0x1c0f8, "02000000", "01000000", "LDAC service mode 2 -> internal quality 1"),
        ),
        MW: (
            p(0x17014, "0163", "0463", "LDAC default quality: store r4=1 instead of r1=0"),
        ),
    },
    "sbc-xq": {
        TX: (
            p(0x6412, "2326", "2b26", "SBC service mode 1: bitpool 35 -> 43"),
            p(0x641a, "3526", "2b26", "SBC service mode 0: bitpool 53 -> 43"),
        ),
        MW: (
            p(0x17006, "3521", "2b21", "SBC middleware default bitpool 53 -> 43"),
        ),
    },
    "aac-hq": {
        AAC: (
            p(0x2663a, "2069a84200f0a5802561", "4ef60000c0f203002061",
              "AACENC_BITRATE: force 256000 bps (0x3e800)"),
        ),
    },
}


def sha(data):
    return hashlib.sha256(data).hexdigest()


def elf(data):
    if len(data) < 52 or data[:7] != b"\x7fELF\x01\x01\x01":
        raise ValueError("not ELF32 little-endian")
    if struct.unpack_from("<HH", data, 16) != (3, 40):
        raise ValueError("not ARM ET_DYN")
    phoff, shoff = struct.unpack_from("<II", data, 28)
    phsize, phnum, shsize, shnum = struct.unpack_from("<HHHH", data, 42)
    if phnum and (not phoff or phsize < 32 or phoff + phsize * phnum > len(data)):
        raise ValueError("invalid ELF program headers")
    if shnum and (not shoff or shsize < 40 or shoff + shsize * shnum > len(data)):
        raise ValueError("invalid ELF section headers")
    for i in range(shnum):
        off = shoff + i * shsize
        kind, _, _, fileoff, size = struct.unpack_from("<IIIII", data, off + 4)
        if kind != 8 and size and fileoff + size > len(data):
            raise ValueError("ELF section extends beyond file")


def check(data, name):
    elf(data)
    expected = {BASE[name]}
    if name == SOUND:
        expected.add(V211_HASH)
    actual = sha(data)
    if actual not in expected:
        raise ValueError(f"{name}: unexpected SHA-256 {actual}; expected {sorted(expected)}")


def locate(root, name):
    direct = root / name
    if direct.is_file():
        return direct
    for relative in (Path("vendor/sony/lib") / name, Path("lib") / name):
        candidate = root / relative
        if candidate.is_file():
            return candidate
    matches = sorted(root.rglob(name))
    if len(matches) == 1:
        return matches[0]
    raise FileNotFoundError(f"{name}: expected one file under {root}, found {len(matches)}")


def patch(data, name, patches):
    result = bytearray(data)
    for item in patches:
        if len(item.old) != len(item.new):
            raise ValueError("patch changes size")
        current = bytes(result[item.offset:item.offset + len(item.old)])
        if current == item.new:
            raise ValueError(f"{name}: already patched: {item.label} @0x{item.offset:x}")
        if current != item.old:
            raise ValueError(f"{name}: {item.label} @0x{item.offset:x}: expected {item.old.hex()}, got {current.hex()}")
        result[item.offset:item.offset + len(item.old)] = item.new
    elf(result)
    return bytes(result)


def run(root, output, flags):
    unknown = set(flags) - set(PATCHES)
    if unknown:
        raise ValueError(f"unknown flags: {sorted(unknown)}")
    if not flags:
        flags = tuple(PATCHES)
    if output.resolve() == root.resolve():
        raise ValueError("output must differ from input root")
    selected = set()
    files = {}
    for flag in flags:
        for name, changes in PATCHES[flag].items():
            selected.add(name)
            files.setdefault(name, []).extend(changes)
    prepared = {}
    for name in sorted(selected):
        source = locate(root, name)
        data = source.read_bytes()
        check(data, name)
        if name == SOUND and sha(data) == V211_HASH:
            for item in V211:
                if data[item.offset:item.offset+len(item.new)] != item.new:
                    raise ValueError(f"v2.11 precondition failed: {item.label}")
        patched = patch(data, name, files[name])
        prepared[name] = (source, data, patched)
    output.mkdir(parents=True, exist_ok=True)
    manifest = {"schema": 1, "flags": list(flags), "files": {}}
    for name, (source, data, patched) in prepared.items():
        target = output / name
        if target.resolve() == source.resolve() or (target.exists() and target.resolve() == source.resolve()):
            raise ValueError("output would mutate an input")
        target.write_bytes(patched)
        manifest["files"][name] = {
            "input": str(source), "output": str(target), "input_sha256": sha(data),
            "output_sha256": sha(patched), "size": len(patched),
            "patches": [{"offset": f"0x{x.offset:x}", "old": x.old.hex(), "new": x.new.hex(),
                         "label": x.label} for x in files[name]],
        }
    (output / "manifest.json").write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    return manifest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input-dir", type=Path, default=DEFAULT_ROOT)
    parser.add_argument("--output-dir", type=Path, required=True)
    parser.add_argument("--bt-dsp", action="store_true")
    parser.add_argument("--ldac-hq", action="store_true")
    parser.add_argument("--sbc-xq", action="store_true")
    parser.add_argument("--aac-hq", action="store_true")
    args = parser.parse_args()
    flags = [k for k in PATCHES if getattr(args, k.replace("-", "_"))]
    try:
        run(args.input_dir.resolve(), args.output_dir.resolve(), flags)
    except (ValueError, OSError) as error:
        parser.exit(1, f"error: {error}\n")


if __name__ == "__main__":
    main()
