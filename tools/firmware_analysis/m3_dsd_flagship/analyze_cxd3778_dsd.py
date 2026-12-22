#!/usr/bin/env python3
"""Offline M3 firmware evidence; all writes stay in this script's directory."""
import argparse
import hashlib
import io
import lzma
import re
import stat
import struct
import subprocess
import sys
import zlib
from pathlib import Path

from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_THUMB
from dissect.extfs import ExtFS
from elftools.elf.elffile import ELFFile

OUT = Path(__file__).resolve().parent
ROOT = OUT.parents[2]
EX = ROOT / "extracted"
KERNELS = {
    "a50": EX / "mrw_a50_port/boot_unpacked/kernel",
    "stock": EX / "stock_v1.10/boot_unpacked/kernel",
}
IMAGES = {
    "a50": EX / "mrw_a50_port/images/system.img",
    "wm1": EX / "wm1_v3.02/verified_upg/system.img",
    "w1": EX / "walkman_one_a40_26.09/verified_upg/system.img",
}
PACKAGES = {
    "wm1": EX / "wm1_v3.02/cab_extracted/Data/Device/NW_WM_FW.UPG",
    "w1": EX / "walkman_one_a40_26.09/installer/Data/Device/NW_WM_FW.UPG",
}
KAS = bytes.fromhex("a0d2b1317794074aff77dd2afb9c7aa6b28d6cf24a5e5eb60df87a87eb562de5")
WM1_KAS = {
    "wm1a": bytes.fromhex("e8d171a5d92f35eed9658c03fb9f86a169591659851fd7c49525f587a70b526c"),
    "wm1z": bytes.fromhex("2b07114f06d0f63b8ef8e31c8bc9332c7bd70281f7f8d2f80dab58cd36f82c82"),
}
KEY = b"9cc4419c8bef488c"
IV = b"6063ce1efa1d543a"
PAT = re.compile(rb"[\x20-\x7e]{4,}")
TERMS = re.compile(rb"cxd3778|dsd|balanced|btl|single.?end|jack|s-master|smaster|dsee|vinyl|phase|soxr|resampl|dsp|dac|headphone|mixer|icx|adler|snd_soc|sony", re.I)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def text(data):
    for match in PAT.finditer(data):
        if TERMS.search(match.group()):
            yield match.start(), match.group().decode("ascii")


def aes(data, key, mode="ecb"):
    args = ["openssl", "enc", "-aes-128-" + mode, "-d", "-nopad", "-K", key.hex()]
    if mode == "cbc":
        args.extend(["-iv", IV.hex()])
    return subprocess.run(args, input=data, capture_output=True, check=True).stdout


def package(path):
    with path.open("rb") as stream:
        outer = stream.read()
    if "wm1_v3.02" in str(path):
        for name, candidate in WM1_KAS.items():
            key_sig = aes(candidate, KEY, "cbc")
            key, sig = key_sig[:16], key_sig[16:32]
            hdr = aes(outer[16:48], key)
            if hdr[:16] == sig:
                print(f"MODEL {name}")
                break
        else:
            raise ValueError("no WM1 model key matched")
    else:
        key_sig = aes(KAS, KEY, "cbc")
        key, sig = key_sig[:16], key_sig[16:32]
    if hashlib.md5(outer[16:]).digest() != outer[:16]:
        raise ValueError("outer MD5 mismatch")
    hdr = aes(outer[16:48], key)
    if hdr[:16] != sig:
        raise ValueError(f"signature mismatch: expected={sig.hex()} actual={hdr[:16].hex()}")
    count = struct.unpack_from("<I", hdr, 16)[0]
    table = aes(outer[48:48 + count * 16], key)
    for i in range(count):
        off, size, a, b = struct.unpack_from("<4I", table, i * 16)
        raw = aes(outer[off:off + ((size + 15) & ~15)], key, "cbc")[:size]
        print(f"entry {i}: off=0x{off:x} size={size} fields={a},{b} head={raw[:32].hex()} sha256={sha(raw)}")
        yield i, raw


def decompress_chunks(raw):
    pos = 0
    while pos + 4 <= len(raw):
        size = struct.unpack_from("<I", raw, pos)[0]
        if not size:
            break
        if pos + 4 + size > len(raw):
            raise ValueError(f"invalid chunk at {pos:#x}: {size}")
        yield zlib.decompress(raw[pos + 4:pos + 4 + size])
        pos += size + 4


def find_compression(data):
    sigs = {"gzip": b"\x1f\x8b\x08", "xz": b"\xfd7zXZ\x00", "lzma-alone": b"\x5d\x00\x00\x80\x00",
            "lzma-alone-small": b"\x5d\x00\x00\x00\x01", "lzo": b"\x89LZO", "lz4": b"\x02\x21\x4c\x18",
            "zstd": b"\x28\xb5\x2f\xfd"}
    for name, magic in sigs.items():
        for match in re.finditer(re.escape(magic), data):
            off = match.start()
            print(f"{name} {off:#x} {data[off:off+24].hex()}")
            if name == "gzip" and data[off+3] & 0xe0 == 0:
                try:
                    dec = zlib.decompressobj(31)
                    raw = dec.decompress(data[off:], 32*1024*1024)
                    print(f"  gzip candidate {off:#x}: {len(raw)} eof={dec.eof} {raw[:32]!r}")
                    if len(raw) > 1000000:
                        yield name, off, raw
                except zlib.error as e:
                    print(f"  invalid gzip: {e}")
            if name == "xz" and data[off+6:off+8] in (b"\x00\x04", b"\x00\x01"):
                try:
                    dec = lzma.LZMADecompressor(format=lzma.FORMAT_XZ)
                    raw = dec.decompress(data[off:], 32*1024*1024)
                    print(f"  xz candidate {off:#x}: {len(raw)} eof={dec.eof} {raw[:32]!r}")
                    if len(raw) > 1000000:
                        yield name, off, raw
                except lzma.LZMAError as e:
                    print(f"  invalid xz: {e}")
            if name.startswith("lzma-alone"):
                try:
                    dec = lzma.LZMADecompressor(format=lzma.FORMAT_ALONE)
                    raw = dec.decompress(data[off:], 32*1024*1024)
                    print(f"  lzma candidate {off:#x}: {len(raw)} eof={dec.eof} {raw[:32]!r}")
                    if len(raw) > 1000000:
                        yield name, off, raw
                except lzma.LZMAError as e:
                    print(f"  invalid lzma: {e}")


def symbols(data):
    elf = ELFFile(io.BytesIO(data))
    for name in (".dynsym", ".symtab"):
        section = elf.get_section_by_name(name)
        if section is None:
            continue
        for sym in section.iter_symbols():
            if TERMS.search(sym.name.encode()):
                yield name, sym.name, sym["st_value"], sym["st_size"], sym["st_shndx"]


def summary():
    for path in sorted(OUT.glob("*kernel*.bin")):
        data = path.read_bytes()
        print(f"KERNEL {path.name}")
        for needle in [b"Linux version", b"cxd3778gf_init", b"cxd3778gf_set_icx_dsd_setting",
                       b"get_jack_status_se", b"cxd3778gf_get_jack_status_btl", b"cxd3778gf_i2c_probe",
                       b"cxd3778gf", b"dsdenc", b"balanced", b"single-ended", b"headphone smaster se gain mode",
                       b"headphone smaster btl gain mode", b"jack mode", b"DAI_CXD3778GF_ICX", b"mt_soc", b"cxd3778gf-codec"]:
            offsets = [m.start() for m in re.finditer(re.escape(needle), data, re.I)]
            print(f" {needle.decode()} count={len(offsets)} offsets={','.join(hex(n) for n in offsets[:15])}")
        if b"cxd3778gf_init" in data:
            start = data.index(b"cxd3778gf_init")
            for match in PAT.finditer(data, start, start + 17000):
                value = match.group().decode("ascii")
                if any(x in value.lower() for x in ["cxd3778", "dsd", "jack", "smaster", "btl", "balanced", "single", "dai", "headphone", "dac"]):
                    print(f" {match.start():#x} {value}")
        for off in [data.find(b"cxd3778gf_set_icx_dsd_setting"), data.find(b"cxd3778gf_get_jack_status_btl")]:
            for base in [0xc0000000, 0xc0008000, 0x80000000, 0x80008000]:
                pointer = struct.pack("<I", base + off)
                found = [m.start() for m in re.finditer(re.escape(pointer), data)]
                print(f" POINTER {off:#x}+{base:#x}: {[hex(x) for x in found[:15]]}")
    for p in sorted(OUT.glob("*.so")):
        data = p.read_bytes()
        print(f"ELF {p.name} size={len(data)} sha256={sha(data)}")
        elf = ELFFile(io.BytesIO(data))
        for section_name in (".dynsym",):
            section = elf.get_section_by_name(section_name)
            if section is None:
                continue
            for s in section.iter_symbols():
                n = s.name
                if any(x in n.lower() for x in ["dsdnative", "dsd64native", "dsd128native", "dsd256native", "dsd256proc", "nativeplaying", "jack", "balanced", "btl", "smaster", "dsee", "vinyl", "phase", "soxr", "customdsp", "resampl", "setoperationmode"]):
                    print(f" SYM {s['st_value']:#x} {s['st_size']:#x} {s['st_shndx']} {n}")
        for match in PAT.finditer(data):
            n = match.group().decode("ascii")
            if not n.startswith(("_Z", "lib", "a_coef")) and len(n) < 150 and any(x in n.lower() for x in ["native", "balanced", "btl", "jack mode", "jack status", "single", "dsdenc", "dsd-out", "s-master", "smaster", "dsee", "vinyl", "phase", "soxr", "customdsp", "resampl"]):
                print(f" STR {match.start():#x} {n}")
    for label in ("a50", "wm1", "w1"):
        for p in sorted(OUT.glob(label + "_*.dcfg")):
            print(f"CFG {p.name}: {p.read_bytes().hex()}")


def disasm_elf(path, terms):
    data = path.read_bytes()
    elf = ELFFile(io.BytesIO(data))
    symtab = elf.get_section_by_name(".dynsym")
    for s in symtab.iter_symbols():
        if not any(t.lower() in s.name.lower() for t in terms):
            continue
        addr = s["st_value"] & ~1
        size = s["st_size"]
        for seg in elf.iter_segments():
            if seg["p_type"] == "PT_LOAD" and seg["p_vaddr"] <= addr < seg["p_vaddr"] + seg["p_filesz"]:
                off = addr - seg["p_vaddr"] + seg["p_offset"]
                print(f"FUNCTION {path.name} {s.name} VA={addr:#x} file={off:#x} size={size:#x}")
                cs = Cs(CS_ARCH_ARM, CS_MODE_THUMB if s["st_value"] & 1 else CS_MODE_ARM)
                for i in cs.disasm(data[off:off+size], addr):
                    print(f" {i.address:#x} {i.bytes.hex()} {i.mnemonic} {i.op_str}")
                break


def feature_gate(path):
    data = path.read_bytes()
    elf = ELFFile(io.BytesIO(data))
    symtab = elf.get_section_by_name(".dynsym")
    for s in symtab.iter_symbols():
        if "IsFeaturedSeHpDsdNative" not in s.name:
            continue
        addr = s["st_value"] & ~1
        print(f"GATE {path.name} addr={addr:#x}")
        for instruction in (0x0c, 0x10, 0x28, 0x4e):
            pc = (addr + instruction + 4) & ~3
            offset = (int.from_bytes(data[addr+instruction:addr+instruction+2], "little") & 0xff) * 4
            literal = pc + offset
            delta = struct.unpack_from("<I", data, literal)[0]
            print(f" LITERAL instruction={addr+instruction:#x} pool={literal:#x} delta={delta:#x} target={(pc+delta):#x}")
        cs = Cs(CS_ARCH_ARM, CS_MODE_THUMB)
        for i in cs.disasm(data[addr:addr+s['st_size']], addr):
            print(f" {i.address:#x} {i.mnemonic} {i.op_str}")
    for off in [0x6fe8, 0x7024, 0x6f64]:
        print(f" HELPER {off:#x} {data[off:off+12].hex()}")
        for i in Cs(CS_ARCH_ARM, CS_MODE_THUMB).disasm(data[off:off+12], off):
            print(f"  {i.address:#x} {i.mnemonic} {i.op_str}")


def xrefs(path, names):
    data = path.read_bytes()
    elf = ELFFile(io.BytesIO(data))
    dyn = elf.get_section_by_name(".dynsym")
    rel = elf.get_section_by_name(".rel.plt")
    for index, r in enumerate(rel.iter_relocations()):
        sym = dyn.get_symbol(r["r_info_sym"])
        if not any(n.lower() in sym.name.lower() for n in names):
            continue
        print(f"RELOC {path.name} {sym.name} {r['r_offset']:#x}")
        plt = elf.get_section_by_name(".plt")
        target = plt["sh_addr"] + 20 + 12 * index
        targetoff = plt["sh_offset"] + 20 + 12 * index
        print(f" PLT {target:#x} {data[targetoff:targetoff+12].hex()}")
        for i in Cs(CS_ARCH_ARM, CS_MODE_ARM).disasm(data[targetoff:targetoff+12], target):
            print(f"  {i.address:#x} {i.mnemonic} {i.op_str}")
        for seg in elf.iter_segments():
            if seg["p_type"] != "PT_LOAD" or not seg["p_flags"] & 1:
                continue
            lo = seg["p_offset"]
            hi = lo + seg["p_filesz"]
            base = seg["p_vaddr"] - lo
            for pos in range(lo, hi-3, 2):
                a, b = struct.unpack_from("<HH", data, pos)
                if a & 0xf800 == 0xf000 and b & 0xc000 == 0xc000:
                    s = (a >> 10) & 1
                    j1 = (b >> 13) & 1
                    j2 = (b >> 11) & 1
                    imm = ((a & 0x3ff) << 12) | ((b & 0x7ff) << 1)
                    imm |= ((j1 ^ s ^ 1) << 23) | ((j2 ^ s ^ 1) << 22) | (s << 24)
                    if s:
                        imm -= 1 << 25
                    pc = pos + base + 4
                    if not b & 0x1000:
                        pc &= ~3
                    if ((pc + imm) & ~1) == (target & ~1):
                        print(f" XREF {pos:#x}")


def disasm_kernel(path):
    data = path.read_bytes()
    for name in [b"cxd3778gf_set_icx_dsd_setting", b"cxd3778gf_get_jack_status_btl", b"cxd3778gf_get_jack_status_se"]:
        off = data.find(name)
        if off < 0:
            continue
        pointer = struct.pack("<I", 0xc0008000 + off)
        refs = [m.start() for m in re.finditer(re.escape(pointer), data)]
        print(f"KERNEL {path.name} {name.decode()} string={off:#x} refs={[hex(x) for x in refs]}")
        for ref in refs:
            if ref > 0x700000:
                continue
            print(f" NEAR {ref:#x} {data[ref-48:ref+48].hex()}")
            cs = Cs(CS_ARCH_ARM, CS_MODE_ARM)
            for i in cs.disasm(data[ref-0x180:ref+0x20], 0xc0008000 + ref-0x180):
                print(f"  {i.address:#x} {i.bytes.hex()} {i.mnemonic} {i.op_str}")


def report_blob(path, label):
    data = path.read_bytes()
    print(f"BLOB {label} size={len(data)} sha256={sha(data)}")
    if data[:4] == b"\x7fELF":
        for section, name, value, size, shndx in symbols(data):
            print(f"SYM {section} {value:#x} {size:#x} {shndx} {name}")
    for off, value in text(data):
        print(f"STR {off:#x} {value}")


def report_ext4(path, label, inventory=False):
    fs = ExtFS(path.open("rb"))
    print(f"IMAGE {label} blocks={fs.block_count} blocksize={fs.block_size}")
    for name in ("build.prop", "default.prop", "init.rc", "vendor/sony/etc/capability_00.xml"):
        try:
            contents = fs.get("/" + name).open().read()
            print(f"PROPERTY {label} /{name} size={len(contents)} sehp.dsd={contents.find(b'sehp.dsd')}")
        except (ValueError, FileNotFoundError):
            print(f"PROPERTY {label} /{name} missing")
    if inventory:
        for name in fs.walk("/"):
            print(name)
    targets = ["/vendor/sony/lib/libSoundServiceFw.so", "/vendor/sony/lib/libEffectCtrlDmp.so",
               "/vendor/sony/lib/libaudiohal-adleralsa.so", "/vendor/sony/lib/libDmpFeature.so",
               "/vendor/sony/lib/libDmpConfig.so", "/vendor/sony/bin/HgrmMediaPlayerApp",
               "/vendor/sony/etc/effector_params", "/usr/share/audio_dac",
               "/vendor/sony/etc/capability_00.xml", "/etc/asound.conf",
               "/vendor/sony/etc/default-capability_w_internal.xml"]
    for target in targets:
        try:
            inode = fs.get(target)
            if stat.S_ISDIR(inode.filetype):
                for child in inode.iterdir():
                    if not child.filename.startswith("."):
                        childpath = target + "/" + child.filename
                        try:
                            contents = fs.get(childpath).open().read()
                            print(f"TABLE {childpath} size={len(contents)} sha256={sha(contents)} first={contents[:24].hex()}")
                            if contents[:4] == b"\x7fELF" or child.filename.endswith((".dcfg", ".xml")):
                                (OUT / f"{label}_{child.filename}").write_bytes(contents)
                        except (ValueError, OSError) as exc:
                            print(f"SKIP {childpath}: {exc}")
            else:
                contents = inode.open().read()
                dest = OUT / f"{label}_{Path(target).name}"
                dest.write_bytes(contents)
                print(f"FILE {target} inode={inode.inum} size={len(contents)} sha256={sha(contents)}")
        except (ValueError, FileNotFoundError) as exc:
            print(f"MISSING {target}: {exc}")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("action", choices=["kernel", "inventory", "package", "elf", "scan", "summary", "disasm", "xrefs"])
    parser.add_argument("target", nargs="?", default="all")
    args = parser.parse_args()
    if args.action == "summary":
        summary()
    elif args.action == "xrefs":
        for path in sorted(OUT.glob("*.so")):
            if "DmpFeature" in path.name or "SoundServiceFw" in path.name:
                xrefs(path, ["property_get", "IsFeaturedSeHpDsdNative"])
    elif args.action == "disasm":
        for path in sorted(OUT.glob("*.so")):
            if "DmpFeature" in path.name or "audiohal-adleralsa" in path.name:
                disasm_elf(path, ["IsFeaturedSeHpDsdNative", "IsDsd64NativeCapable", "IsDsd128NativeCapable", "IsDsd256NativeCapable"])
            if "DmpFeature" in path.name:
                feature_gate(path)
            if "SoundServiceFw" in path.name:
                disasm_elf(path, ["ResolveProcCond"])
        for path in sorted(OUT.glob("*kernel*.bin")):
            disasm_kernel(path)
    elif args.action == "kernel":
        for label, path in KERNELS.items():
            if args.target not in ("all", label):
                continue
            data = path.read_bytes()
            print(f"KERNEL {label} size={len(data)} sha256={sha(data)}")
            for name, off, raw in find_compression(data):
                (OUT / f"{label}_kernel_{name}_{off:x}.bin").write_bytes(raw)
                print(f"DECOMP {label} {name} {off:#x} size={len(raw)} sha256={sha(raw)}")
    elif args.action == "scan":
        for path in sorted(OUT.glob("*kernel*.bin")):
            if args.target not in ("all", path.name):
                continue
            data = path.read_bytes()
            print(f"KERNEL {path.name} size={len(data)} sha256={sha(data)}")
            for off, value in text(data):
                if re.search(r"cxd3778|dsd|balanced|btl|single|jack|s.master|smaster|dsee|vinyl|phase|soxr|resampl|dac|headphone|mixer|icx|adler|snd_soc|sony|linux version|dtb|dts|of_match|platform", value, re.I):
                    print(f"STR {off:#x} {value}")
    elif args.action == "inventory":
        for label, path in IMAGES.items():
            if args.target in ("all", label):
                report_ext4(path, label)
    elif args.action == "package":
        for label, path in PACKAGES.items():
            if args.target not in ("all", label):
                continue
            print(f"PACKAGE {label}")
            for index, raw in package(path):
                if index == 2 and raw[4:6] == b"\x78\xda":
                    raw = b"".join(decompress_chunks(raw))
                    print(f"DECOMP package {label} entry={index} size={len(raw)} sha256={sha(raw)}")
                if index == 2 and raw.startswith(b"ANDROID!"):
                    (OUT / f"{label}_boot.img").write_bytes(raw)
                    size = struct.unpack_from("<I", raw, 8)[0]
                    page = struct.unpack_from("<I", raw, 36)[0]
                    off = page
                    kernel = raw[off:off + size]
                    (OUT / f"{label}_kernel").write_bytes(kernel)
                    print(f"KERNEL package {label} size={len(kernel)} sha256={sha(kernel)}")
                    for name, start, decoded in find_compression(kernel):
                        (OUT / f"{label}_kernel_{name}_{start:x}.bin").write_bytes(decoded)
                        print(f"DECOMP {label} {name} {start:#x} size={len(decoded)} sha256={sha(decoded)}")
    elif args.action == "elf":
        for path in sorted(OUT.glob("*.so")) + sorted(OUT.glob("*HgrmMediaPlayerApp")):
            if args.target in ("all", path.name):
                report_blob(path, path.name)
        for label, root in (("a50", EX / "mrw_a50_port/rootfs_system/vendor/sony"), ("stock", EX / "stock_v1.10/rootfs_system/vendor/sony")):
            if args.target not in ("all", label):
                continue
            for name in ("lib/libSoundServiceFw.so", "lib/libEffectCtrlDmp.so", "lib/libaudiohal-adleralsa.so", "bin/HgrmMediaPlayerApp"):
                path = root / name
                if path.exists():
                    report_blob(path, f"{label}_{path.name}")


if __name__ == "__main__":
    main()
