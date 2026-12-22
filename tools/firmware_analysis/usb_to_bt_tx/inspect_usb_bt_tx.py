#!/usr/bin/env python3
"""Read-only ELF/ARM/Thumb and literal inspection for the USB-to-BT study."""

import argparse
import hashlib
import io
import re
import struct
from pathlib import Path

from elftools.elf.elffile import ELFFile


ROOT = Path(__file__).resolve().parents[3]
BASE = ROOT / "extracted" / "mrw_a50_port" / "rootfs_system"


def target(name):
    if Path(name).is_file():
        return Path(name)
    custom = ROOT / "tools" / "custom_dsp" / name
    if custom.is_file():
        return custom
    return next(p for p in BASE.rglob(name) if p.is_file())


def num(value):
    return int(value, 0)


def symbols(data, pattern):
    e = ELFFile(io.BytesIO(data))
    for section in (".dynsym", ".symtab"):
        table = e.get_section_by_name(section)
        if not table:
            continue
        for symbol in table.iter_symbols():
            if (symbol.entry.st_value or (symbol.entry.st_shndx == "SHN_UNDEF" and pattern != ".")) and re.search(pattern, symbol.name, re.I):
                print(f"{section} {symbol.entry.st_value:08x} {symbol.entry.st_size:x} {symbol.name}")


def strings(data, pattern):
    for m in re.finditer(rb"[\x20-\x7e]{4,}", data):
        if re.search(pattern, m.group().decode("ascii"), re.I):
            print(f"{m.start():08x} {m.group().decode('ascii')[:400]}")


def instructions(data, start, end):
    from capstone import Cs, CS_ARCH_ARM, CS_MODE_THUMB
    md = Cs(CS_ARCH_ARM, CS_MODE_THUMB)
    md.skipdata = True
    md.detail = True
    for i in md.disasm(data[start:end], start):
        print(f"{i.address:08x} {i.bytes.hex():10} {i.mnemonic:8} {i.op_str}")


def refs(data, value):
    for m in re.finditer(re.escape(struct.pack("<I", value)), data):
        print(f"{m.start():08x}")


def literals(data, start, end):
    from capstone import Cs, CS_ARCH_ARM, CS_MODE_THUMB
    md = Cs(CS_ARCH_ARM, CS_MODE_THUMB)
    md.skipdata = True
    pending = {}
    for i in md.disasm(data[start:end], start):
        add = re.match(r"(\w+), pc$", i.op_str)
        if i.mnemonic == "add" and add and add.group(1) in pending:
            pool, value = pending.pop(add.group(1))
            print(f"{i.address:08x} pool={pool:08x} value={value:08x} pc_target={(i.address+4+value):08x}")
        if i.mnemonic != "ldr":
            continue
        m = re.match(r"(\w+), \[pc, #(-?0x[0-9a-f]+)\]", i.op_str)
        if not m:
            continue
        p = ((i.address + 4) & ~3) + int(m.group(2), 0)
        if not 0 <= p < len(data) - 3:
            continue
        value = struct.unpack_from("<I", data, p)[0]
        pending[m.group(1)] = (p, value)


def stringrefs(data, start, end, address):
    from capstone import Cs, CS_ARCH_ARM, CS_MODE_THUMB
    md = Cs(CS_ARCH_ARM, CS_MODE_THUMB)
    md.skipdata = True
    pending = {}
    for i in md.disasm(data[start:end], start):
        add = re.match(r"(\w+), pc$", i.op_str)
        if i.mnemonic == "add" and add and add.group(1) in pending:
            pool, value = pending.pop(add.group(1))
            if i.address + 4 + value == address or value == address:
                print(f"{i.address:08x} pool={pool:08x} value={value:08x}")
        if i.mnemonic != "ldr":
            continue
        m = re.match(r"(\w+), \[pc, #(-?0x[0-9a-f]+)\]", i.op_str)
        if not m:
            continue
        p = ((i.address + 4) & ~3) + int(m.group(2), 0)
        if 0 <= p < len(data) - 3:
            value = struct.unpack_from("<I", data, p)[0]
            pending[m.group(1)] = (p, value)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("name")
    parser.add_argument("mode", choices=["syms", "strings", "dis", "refs", "literals", "bytes", "sections", "hash", "calls", "stringrefs"])
    parser.add_argument("args", nargs="*")
    opt = parser.parse_args()
    path = target(opt.name)
    data = path.read_bytes()
    if opt.mode == "syms":
        symbols(data, opt.args[0] if opt.args else ".")
    elif opt.mode == "strings":
        strings(data, opt.args[0] if opt.args else ".")
    elif opt.mode == "dis":
        instructions(data, num(opt.args[0]), num(opt.args[1]))
    elif opt.mode == "refs":
        refs(data, num(opt.args[0]))
    elif opt.mode == "literals":
        literals(data, num(opt.args[0]), num(opt.args[1]))
    elif opt.mode == "bytes":
        start, end = map(num, opt.args)
        for p in range(start, end, 16):
            chunk = data[p:p + 16]
            print(f"{p:08x} {chunk.hex(' '):47} {''.join(chr(c) if 32 <= c < 127 else '.' for c in chunk)}")
    elif opt.mode == "sections":
        e = ELFFile(io.BytesIO(data))
        for s in e.iter_sections():
            print(f"{s.name} VA={s['sh_addr']:08x} file={s['sh_offset']:08x} size={s['sh_size']:08x}")
    elif opt.mode == "calls":
        from capstone import Cs, CS_ARCH_ARM, CS_MODE_THUMB
        start, end = map(num, opt.args[:2])
        md = Cs(CS_ARCH_ARM, CS_MODE_THUMB)
        md.skipdata = True
        for i in md.disasm(data[start:end], start):
            if i.mnemonic.startswith("bl") or i.mnemonic.startswith("b.") or i.mnemonic == "bx":
                if len(opt.args) < 3 or re.search(opt.args[2], i.op_str):
                    print(f"{i.address:08x} {i.mnemonic} {i.op_str}")
    elif opt.mode == "stringrefs":
        stringrefs(data, num(opt.args[0]), num(opt.args[1]), num(opt.args[2]))
    else:
        print(f"{path} {len(data)} {hashlib.sha256(data).hexdigest()}")


if __name__ == "__main__":
    main()
