#!/usr/bin/env python3
"""Offline ELF32 ARM evidence for M4. No target execution or adb required."""

import argparse
import hashlib
import re
import struct
from pathlib import Path

from capstone import CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_THUMB, Cs
from elftools.elf.elffile import ELFFile
from elftools.elf.sections import SymbolTableSection


ROOT = Path(__file__).resolve().parents[3] / "extracted" / "mrw_a50_port" / "rootfs_system"
TARGETS = {
    "scanner": "vendor/sony/lib/libMediaStoreService.so",
    "one": "vendor/sony/lib/libOneTrackPlayerService.so",
    "player": "vendor/sony/lib/libPlayerService.so",
    "mw": "vendor/sony/lib/libBtMw.so",
    "transmitter": "vendor/sony/lib/libBtTransmitterService.so",
    "common": "vendor/sony/lib/libBtCommonService.so",
    "comp": "vendor/sony/lib/libBtCompIf.so",
    "hal": "vendor/sony/lib/libaudiohal-a2dpsnksingletrack.so",
    "btplayer": "vendor/sony/lib/libBtPlayerService.so",
    "core": "lib/libMtkOmxCore.so",
    "flac": "lib/libMtkOmxFlacDec.so",
    "mp3": "lib/libMtkOmxMp3Dec.so",
    "wma": "lib/libMtkOmxWmaDec.so",
    "wmapro": "lib/libMtkOmxWmaProDec.so",
    "g711": "lib/libMtkOmxG711Dec.so",
    "btcust": "lib/libbtcust.so",
    "btcust_tab": "lib/libbtcust_tab.so",
    "mtkbt": "bin/mtkbt",
    "blueangel": "lib/libbluetooth.blueangel.so",
    "btstd": "lib/libbtstd.so",
    "ldac": "lib/libldacBTBC.so",
    "aptx": "lib/libaptX-1.0.18-rel-linux2.6-ARMv7A-hf.so",
    "aptxhd": "lib/libaptXHD-1.0.5-rel-linux2.6-ARMv7A-hf.so",
    "sbc": "lib/libsbc_enc.so",
}


class Image:
    def __init__(self, path):
        self.path = path
        self.data = path.read_bytes()
        self.elf = ELFFile(path.open("rb"))
        self.sections = {s.name: s for s in self.elf.iter_sections()}
        self.symbols = {}
        self.needed = []
        for section in self.elf.iter_sections():
            if isinstance(section, SymbolTableSection):
                for sym in section.iter_symbols():
                    if sym["st_value"] and sym["st_shndx"] != "SHN_UNDEF":
                        self.symbols[sym["st_value"] & ~1] = sym.name
            if section.name == ".dynamic":
                for tag in section.iter_tags():
                    if tag.entry.d_tag in ("DT_NEEDED", "DT_SONAME", "DT_RPATH", "DT_RUNPATH"):
                        self.needed.append((tag.entry.d_tag, tag.needed if tag.entry.d_tag == "DT_NEEDED" else tag.soname if tag.entry.d_tag == "DT_SONAME" else tag.rpath if tag.entry.d_tag == "DT_RPATH" else tag.runpath))
        self.strings = []
        for name, section in self.sections.items():
            if not name.startswith((".rodata", ".data.rel.ro")):
                continue
            data = section.data()
            for match in re.finditer(rb"[\x20-\x7e]{4,}", data):
                value = match.group().decode("ascii")
                self.strings.append((section["sh_addr"] + match.start(), name, value))
        self.text = self.sections.get(".text")
        self.exidx = self.sections.get(".ARM.exidx")
        self.instructions = None

    def instructions_cached(self):
        if self.instructions is not None:
            return self.instructions
        if not self.text:
            return []
        self.instructions = []
        data = self.text.data()
        base = self.text["sh_addr"]
        for start in range(0, len(data), 4):
            if start + 4 > len(data):
                break
            addr = base + start
            md = Cs(CS_ARCH_ARM, CS_MODE_THUMB if (addr & 1) else CS_MODE_ARM)
            # ARM functions and Thumb functions are mixed; disassemble every aligned
            # 2-byte Thumb boundary plus ARM instructions for the same raw bytes.
            for width in (2,):
                for off in (0, 2):
                    if start + off + width > len(data):
                        continue
                    thumb = Cs(CS_ARCH_ARM, CS_MODE_THUMB)
                    for ins in thumb.disasm(data[start + off:start + off + width], addr + off):
                        if ins.mnemonic.startswith(("ldr", "add")):
                            self.instructions.append((ins.address, ins.mnemonic, ins.op_str, "thumb", ins.bytes.hex()))
            for ins in md.disasm(data[start:start + 4], addr):
                if ins.mnemonic.startswith(("ldr", "add")):
                    self.instructions.append((ins.address, ins.mnemonic, ins.op_str, "arm", ins.bytes.hex()))
        return self.instructions

    def scan(self, pattern):
        compiled = re.compile(pattern, re.I)
        for addr, section, value in self.strings:
            if compiled.search(value):
                print(f"STRING {addr:#010x} {section} {value}")

    def refs(self, target):
        print(f"XREF {self.path.name} {target}")
        addr = int(target, 0) if target.startswith("0x") else None
        if addr is None:
            matches = [(a, v) for a, _, v in self.strings if target.lower() in v.lower()]
            if not matches:
                print("no matching strings")
                return
            addr = matches[0][0]
            print(f"TARGET {addr:#x} {matches[0][1]}")
        base = self.text["sh_addr"]
        data = self.text.data()
        value = struct.pack("<I", addr)
        for name, section in self.sections.items():
            if name.startswith((".data", ".got")):
                raw = section.data()
                for match in re.finditer(re.escape(value), raw):
                    print(f"DATAREF {section['sh_addr'] + match.start():#010x} {name}")
        # Most ARM32 literal loads are 32-bit aligned PC-relative LDR instructions.
        for offset in range(0, len(data) - 3, 2):
            word = struct.unpack_from("<I", data, offset)[0]
            if word & 0x0fff0000 == 0x059f0000:
                if (word >> 28) == 0xf:
                    continue
                pc = base + offset + 8
                imm = word & 0xfff
                literal = pc + (imm if word & (1 << 23) else -imm)
                if base <= literal < base + len(data) and literal + 4 <= base + len(data):
                    pointed = struct.unpack_from("<I", data, literal - base)[0]
                    if pointed == addr:
                        print(f"ARMREF {base + offset:#010x} literal={literal:#x} word={word:#010x}")
                    if (pointed + pc) & 0xffffffff == addr:
                        print(f"ARMRELREF {base + offset:#010x} literal={literal:#x} word={word:#010x} delta={pointed:#x}")
            half = struct.unpack_from("<H", data, offset)[0]
            if half & 0xf800 == 0x4800:
                pc = (base + offset + 4) & ~3
                literal = pc + ((half & 0xff) << 2)
                if base <= literal < base + len(data) and literal + 4 <= base + len(data):
                    pointed = struct.unpack_from("<I", data, literal - base)[0]
                    if pointed == addr:
                        print(f"THUMBREF {base + offset:#010x} literal={literal:#x} half={half:#06x}")
                    for shift in (0, 2, 4, 6, 8):
                        if (pointed + pc + shift) & 0xffffffff == addr:
                            print(f"THUMBRELREF {base + offset:#010x} literal={literal:#x} half={half:#06x} delta={pointed:#x} shift={shift}")
            if offset + 4 <= len(data):
                second = struct.unpack_from("<H", data, offset + 2)[0]
                if half & 0xff7f == 0xf85f and second & 0xf000 == 0xf000:
                    # 32-bit Thumb literal load (PC-relative).
                    literal = (base + offset + 4) & ~3
                    imm = second & 0xfff
                    if half & 0x80:
                        literal += imm
                    else:
                        literal -= imm
                    if base <= literal < base + len(data) and literal + 4 <= base + len(data):
                        pointed = struct.unpack_from("<I", data, literal - base)[0]
                        if pointed == addr:
                            print(f"THUMB32REF {base + offset:#010x} literal={literal:#x}")
                        if (pointed + literal) & 0xffffffff == addr:
                            print(f"THUMB32RELREF {base + offset:#010x} literal={literal:#x} delta={pointed:#x}")

    def disasm(self, addr, size, mode):
        if addr in self.symbols:
            print(f"SYMBOL {self.symbols[addr]}")
        offset = addr - self.text["sh_addr"]
        md = Cs(CS_ARCH_ARM, CS_MODE_THUMB if mode == "thumb" else CS_MODE_ARM)
        for ins in md.disasm(self.text.data()[offset:offset + size], addr):
            suffix = ""
            if ins.mnemonic.startswith("b") and ins.op_str:
                try:
                    value = int(ins.op_str.split()[0].removeprefix("#"), 0)
                    if value in self.symbols:
                        suffix = f" ; {self.symbols[value]}"
                except ValueError:
                    pass
            print(f"{ins.address:#010x} {ins.bytes.hex():10s} {ins.mnemonic:10s} {ins.op_str}{suffix}")

    def hexdump(self, addr, size):
        for section in self.sections.values():
            if section["sh_addr"] <= addr < section["sh_addr"] + section["sh_size"]:
                offset = section["sh_offset"] + addr - section["sh_addr"]
                for pos in range(0, size, 16):
                    chunk = self.data[offset + pos:offset + pos + 16]
                    if not chunk:
                        break
                    print(f"{addr + pos:#010x} {chunk.hex(' '):48s}  {''.join(chr(c) if 32 <= c < 127 else '.' for c in chunk)}")
                break

    def calls(self, addr):
        base = self.text["sh_addr"]
        data = self.text.data()
        for off in range(0, len(data) - 3, 2):
            first, second = struct.unpack_from("<HH", data, off)
            if first & 0xf800 == 0xf000 and second & 0xc000 == 0xc000:
                sign = (first >> 10) & 1
                j1 = (second >> 13) & 1
                j2 = (second >> 11) & 1
                imm = (sign << 24) | ((1 ^ j1 ^ sign) << 23) | ((1 ^ j2 ^ sign) << 22)
                imm |= ((first & 0x7ff) << 12) | ((second & 0x7ff) << 1)
                if sign:
                    imm -= 1 << 25
                target = (base + off + 4 + imm) & ~1
                if target == (addr & ~1):
                    print(f"THUMB_CALL {base + off:#010x} -> {target:#010x}")

    def switch(self, addr, count):
        base = self.text["sh_addr"]
        data = self.text.data()
        off = addr - base
        for index in range(count):
            word = struct.unpack_from("<H", data, off + index * 2)[0]
            print(f"{index:#x} -> {addr + word * 2:#010x} ({word:#x})")

    def inventory(self):
        print("SHA256", hashlib.sha256(self.data).hexdigest())
        print("ELF", self.elf["e_machine"], "FLAGS", self.elf.header["e_flags"])
        for name, value in self.needed:
            print("DYNAMIC", name, value)
        for name, section in self.sections.items():
            if name in (".text", ".rodata", ".data", ".data.rel.ro", ".ARM.exidx"):
                print("SECTION", name, f"{section['sh_addr']:#x}", f"{section['sh_offset']:#x}", f"{section['sh_size']:#x}")
        for address, name in sorted(self.symbols.items()):
            print(f"SYMBOL {address:#010x} {name}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("target", choices=sorted(TARGETS))
    parser.add_argument("--root", type=Path, default=ROOT)
    parser.add_argument("--strings")
    parser.add_argument("--refs")
    parser.add_argument("--disasm")
    parser.add_argument("--hex")
    parser.add_argument("--calls")
    parser.add_argument("--switch")
    parser.add_argument("--entries", type=int, default=16)
    parser.add_argument("--size", type=lambda value: int(value, 0), default=160)
    parser.add_argument("--mode", choices=("thumb", "arm"), default="thumb")
    args = parser.parse_args()
    image = Image(args.root / TARGETS[args.target])
    if args.strings:
        image.scan(args.strings)
    elif args.refs:
        image.refs(args.refs)
    elif args.disasm:
        image.disasm(int(args.disasm, 0), args.size, args.mode)
    elif args.hex:
        image.hexdump(int(args.hex, 0), args.size)
    elif args.calls:
        image.calls(int(args.calls, 0))
    elif args.switch:
        image.switch(int(args.switch, 0), args.entries)
    else:
        image.inventory()


if __name__ == "__main__":
    main()
