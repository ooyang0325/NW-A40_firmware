"""Read-only NW-A40 artifact inventory. Run from repo root with Python + pyelftools."""

import argparse
import gzip
import hashlib
import json
import lzma
from pathlib import Path
import re
import struct
import sys

from elftools.elf.elffile import ELFFile
from elftools.elf.sections import SymbolTableSection


PORT = Path(r"extracted\mrw_a50_port")
STOCK = Path(r"extracted\stock_v1.10")
DSD = Path(r"tools\firmware_analysis\m3_dsd_flagship")
STRINGS = re.compile(rb"[ -~]{4,}")
KERNEL_TERMS = re.compile(
    rb"mali_ioctl|Mali device driver|Mali-450|/dev/mali|mali_release|"
    rb"\br[0-9]+p[0-9]+-[0-9]+rel[0-9]+|mt8590|board-icx|"
    rb"parse_tag_(?:mem|cmdline|boot|initrd)|Machine:|ATAG_DFO|"
    rb"bq24262|synaptics-icx|himax-hx8526-icx|mt_usb|"
    rb"audio_source_function|^audio_func$|f_uac[12]|uac[12]_function|android_usb|"
    rb"mtk_trustzone|tz_client|^trustzone$|^tzmem$|stpbt|stpwmt|icx_cradle_ioctl|"
    rb"cxd3778gf_(?:i2c_probe|set_icx_dsd_setting|init|ext_hwinit)|"
    rb"cxd3778gf-dsd-out|DAI_CXD3778GF_ICX", re.I
)
USER_TERMS = re.compile(
    rb"/dev/(?:[^ %/:;]*?(?:mali|trust|tz|stp|wmt|bt|icx|snd|fb)[^ %:;]*)|"
    rb"_mali_(?:uk[ku]_get_api_version|osk_get_version)|"
    rb"\bMali-450 MP\b|\br[0-9]+p[0-9]+-[0-9]+rel[0-9]+|"
    rb"MALI_IOC|MT6625(?:L)?|(?:libbluetooth|libbt|ldac)[^ ]{0,80}|"
    rb"DSD_U(?:8|16|32)|dsd remastering mute", re.I
)
CONFIG = re.compile(
    r"CONFIG_(?:ARCH_MTK.*|ARCH_MT85.*|MACH_MT.*|ATAGS|USE_OF|OF.*|CMDLINE.*|"
    r"ARM_APPENDED_DTB|ARM_ATAG_DTB_COMPAT.*|IKCONFIG.*|CROSS_COMPILE|"
    r"MODULE.*|MODVERSIONS|SMP|PREEMPT.*|HZ.*|HIGH_RES_TIMERS|NO_HZ.*|"
    r"CPU_FREQ.*|VFP.*|NEON|KERNEL_MODE_NEON|AEABI|"
    r".*MALI.*|.*TRUST.*|.*TEE.*|MTK_(?:COMBO.*|BT.*|WMT.*|USB.*|MUSB.*|LCM.*|"
    r"TOUCH.*|FB.*|SND.*|GPU.*)|BT(?:_.*)?|SND_(?:SOC.*|USB.*)|USB_(?:GADGET.*|"
    r"AUDIO.*|ANDROID.*|CONFIGFS.*|F_UAC.*|MUSB.*)|.*(?:CXD3778|BQ24262|LCD|"
    r"ICX|DSDENC|HIMAX|SYNAPTICS).*|IOSCHED.*|DEFAULT_IOSCHED)"
)
INIT = re.compile(
    r"^\s*(?:[^#].*?)?(?:\binsmod\b|wmtLoader|stp_dump|/dev/(?:stp|mali|wmtdetect|"
    r"icx|tz)|\bmtkbt\b|android_usb|icx_pm_helper|SoundServiceFw|\buac\b)", re.I
)


def digest(blob):
    return hashlib.sha256(blob).hexdigest()


def literals(blob, pattern):
    return [
        {"offset": hex(m.start()), "text": m[0].decode("ascii")}
        for m in STRINGS.finditer(blob) if pattern.search(m[0])
    ]


def elf_facts(path, module=False):
    data = path.read_bytes()
    with path.open("rb") as stream:
        elf = ELFFile(stream)
        out = {
            "sha256": digest(data), "elfclass": elf.elfclass,
            "machine": elf["e_machine"], "type": elf["e_type"],
        }
        table = elf.get_section_by_name(".symtab" if module else ".dynsym")
        if isinstance(table, SymbolTableSection):
            out["imports"] = sorted({
                sym.name for sym in table.iter_symbols()
                if sym.name and sym["st_shndx"] == "SHN_UNDEF"
            })
        else:
            out["imports"] = None
        if module:
            section = elf.get_section_by_name(".modinfo")
            out["modinfo"] = [
                line.decode("latin-1").split("=", 1)
                for line in section.data().split(b"\0") if line
            ] if section is not None else None
            out["versions_section"] = elf.get_section_by_name("__versions") is not None
            out["signature_trailer"] = data.endswith(b"~Module signature appended~\n")
        else:
            dynamic = elf.get_section_by_name(".dynamic")
            out["needed"] = [
                tag.needed for tag in dynamic.iter_tags("DT_NEEDED")
            ] if dynamic is not None else None
            out["literals"] = literals(data, USER_TERMS)
    return out


def offsets(blob, magic):
    start = 0
    while (pos := blob.find(magic, start)) >= 0:
        yield pos
        start = pos + 1


def fdt_scan(blob):
    """Distinguish marker coincidences from candidate FDT v16+ headers."""
    hits = list(offsets(blob, bytes.fromhex("d00dfeed")))
    candidates = []
    for pos in hits:
        if pos + 40 > len(blob):
            continue
        _, total, tree, strings, reserve, version, compat, _, str_len, tree_len = (
            struct.unpack_from(">10I", blob, pos)
        )
        if (40 <= total <= len(blob) - pos and 16 <= version <= 17
                and compat <= version and 40 <= reserve <= total - 16
                and reserve % 8 == 0 and 40 <= tree <= total - 4
                and tree % 4 == 0 and 40 <= strings <= total
                and strings + str_len <= total and (version == 16 or tree + tree_len <= total)
                and blob[pos + tree:pos + tree + 4] == b"\0\0\0\1"):
            candidates.append({"offset": hex(pos), "total_size": total})
    return {"magic_offsets": [hex(p) for p in hits], "candidate_headers": candidates}


def boot_facts(data, decoded=None):
    out = {"bytes": len(data), "sha256": digest(data), "fdt": fdt_scan(data)}
    if data.startswith(b"ANDROID!"):
        keys = ("kernel_size", "kernel_addr", "ramdisk_size", "ramdisk_addr",
                "second_size", "second_addr", "tags_addr", "page_size",
                "legacy_dt_size_or_version_word", "legacy_unused_or_os_version")
        out["legacy_header"] = dict(zip(keys, struct.unpack_from("<10I", data, 8)))
        page = out["legacy_header"]["page_size"]
        end = page + out["legacy_header"]["kernel_size"]
        out["cmdline"] = data[64:576].split(b"\0", 1)[0].decode("ascii", "replace")
        out["kernel_bytes"] = boot_facts(data[page:end], decoded)
        return out
    header = 0
    if data[:4] == bytes.fromhex("88 16 88 58") and len(data) >= 512:
        header = 512
        out["mtk_header"] = {
            "bytes": header, "payload_size": struct.unpack_from("<I", data, 4)[0],
            "name": data[8:40].split(b"\0", 1)[0].decode("ascii", "replace"),
        }
    if data[header + 36:header + 40] == bytes.fromhex("18 28 6f 01"):
        start, end = struct.unpack_from("<II", data, header + 40)
        out["arm_zimage"] = {"offset": hex(header), "start_word": start, "end_word": end}
        if 0 < end - start <= len(data) - header:
            out["arm_zimage_trailing_bytes"] = len(data) - header - (end - start)
    xz_offsets = list(offsets(data, b"\xfd7zXZ\x00"))
    out["xz_offsets"] = [hex(p) for p in xz_offsets]
    if decoded is not None:
        for pos in xz_offsets:
            decoder = lzma.LZMADecompressor(format=lzma.FORMAT_XZ)
            try:
                body = decoder.decompress(data[pos:], max_length=len(decoded) + 1)
            except lzma.LZMAError:
                continue
            if decoder.eof and body == decoded:
                out["decoded_xz_match"] = hex(pos)
                break
    return out


def image_facts(data):
    out = {
        "sha256": digest(data), "fdt": fdt_scan(data),
        "banners": literals(data, re.compile(rb"^Linux version [0-9]")),
        "markers": literals(data, KERNEL_TERMS), "ikconfig": None,
    }
    for start in offsets(data, b"IKCFG_ST\x1f\x8b"):
        end = data.find(b"IKCFG_ED", start + 8)
        if end == -1:
            continue
        config = gzip.decompress(data[start + 8:end])
        options = {}
        for line in config.decode("ascii").splitlines():
            if line.startswith("CONFIG_"):
                key, value = line.split("=", 1)
            elif line.startswith("# CONFIG_") and line.endswith(" is not set"):
                key, value = line.split()[1], "n"
            else:
                continue
            if CONFIG.fullmatch(key):
                options[key] = value
        out["ikconfig"] = {
            "offset": hex(start), "sha256": digest(config), "options": options,
        }
        break
    return out


def mali_api(path, sites):
    """Read the two Thumb PC-relative literals at verified symbol sites."""
    with path.open("rb") as stream:
        elf = ELFFile(stream)
        symtab = elf.get_section_by_name(".dynsym")
        out = {}
        for key, name, (insn, opcode) in zip(
            ("ioctl_request", "version_argument"),
            ("_mali_uku_get_api_version", "_mali_base_arch_open"), sites, strict=True
        ):
            symbol, = symtab.get_symbol_by_name(name)
            start = symbol["st_value"] & ~1
            if not (symbol["st_value"] & 1 and start <= insn < start + symbol["st_size"]):
                raise ValueError(f"{name}: not the expected Thumb function")
            stream.seek(next(elf.address_offsets(insn, 2)))
            word, = struct.unpack("<H", stream.read(2))
            if word != opcode:
                raise ValueError(f"{name}: unexpected LDR literal instruction")
            address = ((insn + 4) & ~3) + 4 * (word & 0xFF)
            offset = next(elf.address_offsets(address, 4))
            stream.seek(offset)
            value, = struct.unpack("<I", stream.read(4))
            out[key] = {"function": name, "instruction_va": hex(insn),
                        "literal_va": hex(address), "file_offset": hex(offset),
                        "value": hex(value)}
        return out


def inventory():
    out = {"modules": {}, "user_elf": {}, "init_rc": {}, "images": {}, "boot": {}}
    for root in sorted(Path("extracted").iterdir()):
        if root.is_dir():
            out["modules"][str(root)] = {
                str(p.relative_to(root)): elf_facts(p, module=True)
                for p in sorted(root.rglob("*.ko")) if p.is_file()
            }
    for root in (PORT, STOCK):
        system = root / "rootfs_system"
        for rel in (r"lib\libMali_linux.so", r"lib\libtz_uree.so", r"lib\libbtdrv.so", r"bin\mtkbt",
                    r"bin\wmt_loader", r"bin\stp_dump3"):
            path = system / rel
            if path.is_file() and path.read_bytes()[:4] == b"\x7fELF":
                out["user_elf"][str(path)] = elf_facts(path)
        for path in sorted((root / r"boot_unpacked\ramdisk").rglob("init*.rc")):
            out["init_rc"][str(path)] = [
                {"line": i, "text": line.strip()}
                for i, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1)
                if INIT.search(line)
            ]
    out["mali_api"] = {
        "a50": mali_api(PORT / r"rootfs_system\lib\libMali_linux.so",
                        ((0x723E2, 0x4A02), (0x72DC0, 0x4B23))),
        "stock": mali_api(STOCK / r"rootfs_system\lib\libMali_linux.so",
                          ((0x6A9D0, 0x4902), (0x6B070, 0x4B21))),
    }
    for name, boot, kernel in (
        ("a50", PORT / r"images\boot.img", PORT / r"boot_unpacked\kernel"),
        ("stock", STOCK / r"images\boot.img", STOCK / r"boot_unpacked\kernel"),
        ("wm1", DSD / "wm1_boot.img", DSD / "wm1_kernel"),
    ):
        data = (DSD / f"{name}_kernel_xz_3f14.bin").read_bytes()
        out["images"][name] = image_facts(data)
        out["boot"][name] = {
            str(path): boot_facts(path.read_bytes(), data) for path in (boot, kernel)
        }
    return out


def summary(out):
    for root, modules in out["modules"].items():
        print(f"{root}: {len(modules)} modules")
        for name, row in modules.items():
            info = dict(row["modinfo"] or ())
            print(name, *(repr(info.get(k)) for k in ("vermagic", "license", "depends", "intree")),
                  "versions=", row["versions_section"], "sha256=", row["sha256"][:12])
    for name, row in out["images"].items():
        print(name, row["banners"], row["fdt"], "ikconfig offset:", row["ikconfig"]["offset"])
    for name, row in out["boot"].items():
        print(name, json.dumps(row))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--summary", action="store_true", help="print concise module and boot inventory")
    args = parser.parse_args()
    result = inventory()
    if args.summary:
        summary(result)
    else:
        json.dump(result, sys.stdout, indent=2)
        print()
