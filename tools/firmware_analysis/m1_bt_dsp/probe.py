import argparse
import re
import struct
from pathlib import Path
from elftools.elf.elffile import ELFFile
from capstone import Cs, CS_ARCH_ARM, CS_MODE_THUMB, CS_MODE_MCLASS, CS_OPT_SKIPDATA

ROOT = Path(__file__).resolve().parents[3]
BASE = ROOT / "extracted/mrw_a50_port/rootfs_system"


def elf(name):
    return next(BASE.rglob(name))


def syms(name):
    with elf(name).open("rb") as f:
        e = ELFFile(f)
        return [(s.name, s.entry.st_value, s.entry.st_size) for s in e.get_section_by_name(".dynsym").iter_symbols()]


def dis(name, start, end):
    with elf(name).open("rb") as f:
        e = ELFFile(f)
        section = e.get_section_by_name(".text")
        data = section.data()
        origin = section["sh_addr"]
        md = Cs(CS_ARCH_ARM, CS_MODE_THUMB)
        md.skipdata = True
        md.detail = True
        for i in md.disasm(data[start-origin:end-origin], start):
            print(f"{i.address:08x} {i.bytes.hex():10} {i.mnemonic:8} {i.op_str}")


if __name__ == "__main__":
    a = argparse.ArgumentParser()
    a.add_argument("name")
    a.add_argument("mode", choices=["syms", "dis", "strings", "sections", "xrefs", "data", "refs", "literals"])
    a.add_argument("args", nargs="*")
    o = a.parse_args()
    if o.mode == "syms":
        pat = re.compile(o.args[0] if o.args else ".", re.I)
        print("\n".join(f"{v:x} {s:x} {n}" for n,v,s in syms(o.name) if v and pat.search(n)))
    if o.mode == "dis":
        dis(o.name, int(o.args[0], 0), int(o.args[1], 0))
    if o.mode == "strings":
        data = elf(o.name).read_bytes()
        pat = re.compile(o.args[0] if o.args else ".", re.I)
        for m in re.finditer(rb"[\x20-\x7e]{4,}", data):
            val = m.group().decode()
            if pat.search(val):
                print(f"{m.start():08x} {val[:300]}")
    if o.mode == "sections":
        with elf(o.name).open("rb") as f:
            e = ELFFile(f)
            for s in e.iter_sections():
                print(s.name, hex(s["sh_addr"]), hex(s["sh_offset"]), hex(s["sh_size"]))
    if o.mode == "xrefs":
        d = elf(o.name).read_bytes()
        addr = int(o.args[0], 0)
        for m in re.finditer(re.escape(struct.pack("<I", addr)), d):
            print(f"{m.start():08x}")
        for m in re.finditer(re.escape(struct.pack("<I", addr & 0xffffffff)), d):
            if m.start() % 4 == 0:
                continue
    if o.mode == "data":
        d = elf(o.name).read_bytes()
        a = int(o.args[0], 0)
        b = int(o.args[1], 0)
        for i in range(a, b, 16):
            v = d[i:i+16]
            print(f"{i:08x} {v.hex(' '):47} {' '.join(f'{x:08x}' for x in struct.unpack('<'+'I'*(len(v)//4),v[:len(v)//4*4]))}")
    if o.mode == "refs":
        d = elf(o.name).read_bytes()
        addr = int(o.args[0], 0)
        with elf(o.name).open("rb") as f:
            e = ELFFile(f)
            text = e.get_section_by_name(".text")
            for p in range(text["sh_addr"],text["sh_addr"]+text["sh_size"]-4,4):
                value = struct.unpack_from("<I",d,p)[0]
                if p+value == addr or p+value+4 == addr:
                    print(f"literal {p:08x} value {value:08x}")
                    for i in range(max(text["sh_addr"],p-0x1000),p,2):
                        ins = d[i:i+4]
                        if (ins[1]&0xf8 == 0x48 and ((i+4)&~3)+((ins[0]&0xff)*4) == p) or (ins[0]&0xff == 0xdf and ins[1]&0xff == 0xf8 and ((i+4)&~3)+int.from_bytes(ins[2:4],"little") == p):
                            print(f"  {i:08x} {ins.hex(' ')}")
    if o.mode == "literals":
        d = elf(o.name).read_bytes()
        start,end = (int(x,0) for x in o.args)
        with elf(o.name).open("rb") as f:
            e = ELFFile(f)
            s = e.get_section_by_name(".text")
            md = Cs(CS_ARCH_ARM, CS_MODE_THUMB)
            md.skipdata = True
            for i in md.disasm(s.data(),s["sh_addr"]):
                if i.mnemonic != "ldr": continue
                m = re.match(r"(\w+), \[pc, #(-?0x[0-9a-f]+)\]",i.op_str)
                if not m: continue
                p=((i.address+4)&~3)+int(m.group(2),0)
                if p+4>len(d): continue
                v=struct.unpack_from("<I",d,p)[0]
                target=((i.address+4)&~3)+v
                if start <= target <= end:
                    print(f"{i.address:08x} pool={p:08x} value={v:08x} target={target:08x}")
