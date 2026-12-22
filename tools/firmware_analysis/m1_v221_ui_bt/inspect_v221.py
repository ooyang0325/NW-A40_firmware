#!/usr/bin/env python3
"""Read-only inspection helper for v2.21 ELF and Qt resources."""
import argparse
import re
import struct
import sys
import zlib
from pathlib import Path

from elftools.elf.elffile import ELFFile

sys.stdout.reconfigure(encoding="utf-8")

ROOT = Path(__file__).resolve().parents[3]
BASE = ROOT / "extracted/mrw_a50_port/rootfs_system/vendor/sony"


def elf(name):
    if Path(name).is_file():
        return Path(name)
    return next(BASE.rglob(name))


def strings(data, pattern):
    for m in re.finditer(rb"[\x20-\x7e]{4,}", data):
        if re.search(pattern, m.group().decode(), re.I):
            print(f"{m.start():08x} {m.group().decode()[:350]}")


def symbols(data, pattern):
    import io
    e = ELFFile(io.BytesIO(data))
    for s in e.get_section_by_name(".dynsym").iter_symbols():
        if s.entry.st_value and re.search(pattern, s.name, re.I):
            print(f"{s.entry.st_value:08x} {s.entry.st_size:x} {s.name}")


def disasm(data, start, end):
    from capstone import Cs, CS_ARCH_ARM, CS_MODE_THUMB
    md=Cs(CS_ARCH_ARM,CS_MODE_THUMB)
    md.skipdata=True
    for i in md.disasm(data[start:end],start):
        print(f"{i.address:08x} {i.bytes.hex():10} {i.mnemonic:8} {i.op_str}")


def refs(data, value):
    for m in re.finditer(re.escape(struct.pack("<I",value)),data):
        print(f"{m.start():08x}")


def calls(data, target):
    from capstone import Cs, CS_ARCH_ARM, CS_MODE_THUMB
    md=Cs(CS_ARCH_ARM,CS_MODE_THUMB); md.skipdata=True
    for i in md.disasm(data[0x390c0:0x3a76f4],0x390c0):
        if i.mnemonic.startswith("b") and i.op_str.startswith("#"):
            try: t=int(i.op_str[1:],0)
            except: continue
            if t==target: print(f"{i.address:08x} {i.mnemonic} {i.op_str}")


def literals(data, target):
    from capstone import Cs, CS_ARCH_ARM, CS_MODE_THUMB
    md=Cs(CS_ARCH_ARM,CS_MODE_THUMB); md.skipdata=True
    for i in md.disasm(data[0x390c0:0x3a76f4],0x390c0):
        if i.mnemonic not in ("ldr","ldr.w"): continue
        m=re.match(r"(\w+), \[pc, #(-?0x[0-9a-f]+)\]",i.op_str)
        if not m: continue
        p=((i.address+4)&~3)+int(m.group(2),0)
        if p+4>len(data): continue
        v=struct.unpack_from("<I",data,p)[0]
        if v==target or ((i.address+4)&~3)+v==target:
            print(f"{i.address:08x} pool={p:x} {v:x} {i.op_str}")


def qml(data, term):
    matches=list(re.finditer(re.escape(term.encode()),data))
    for m in matches:
        if not 0x5e0000<m.start()<0x85f000: continue
        starts=list(re.finditer(b"// Copyright",data[0x5e0000:m.start()]))
        if not starts: continue
        s=0x5e0000+starts[-1].start()
        end=data.find(b"\0",m.start())
        print(f"MATCH {m.start():x} BLOCK {s:x} END {end:x}")
        print(data[s:end].decode("utf-8","replace"))


def qm(data):
    def u(off):
        return struct.unpack_from(">I",data,off)[0]
    if data[:16]!=bytes.fromhex("3cb86418caef9c95cd211cbf60a1bddd"): raise ValueError("bad qm magic")
    if data[0x214d:0x214e]==b'\x69':
        pos=0x2152
        end=pos+u(0x214e)
        while pos<end and pos+5<=len(data):
            start=pos; fields={}
            while pos<end and data[pos]!=1:
                tag=data[pos]; n=u(pos+1); pos+=5
                if n==0xffffffff: n=0
                if pos+n>end: raise ValueError((pos,n,end))
                fields[tag]=data[pos:pos+n]; pos+=n
            if pos>=end: break
            pos+=1
            source=fields.get(6,b"").decode("utf8","replace")
            context=fields.get(7,b"").decode("utf8","replace")
            trans=fields.get(3,b"")
            if source.startswith("230"):
                print(f"{start:x} {source} {context} {trans.decode('utf-16be','replace')}")
            if pos==start: break
        return
    for pos in range(16,len(data)-4,1):
        if data[pos:pos+1]!=b'\x42' or pos+5>len(data): continue
        n=u(pos+1); off=pos+5
        if n>100000 or off+n*5>len(data): continue
        if n<10: continue
        try:
            for i in range(n):
                p=off+i*5
                if data[p]!=0x3f: break
                h=u(p+1)
                if h>=len(data): break
            else:
                print(f"hashes {n} @{pos:x}")
        except: pass
    for pos in range(16,len(data)-4):
        if data[pos:pos+1]!=b'\x69': continue
        n=u(pos+1)
        if n>20000 or pos+5+n*4>len(data): continue
        if n<10: continue
        if data[pos+5:pos+9] == bytes(4):
            print(f"possible message block {n} @{pos:x}")
    for tag in (b'\x42',b'\x69',b'\x3f'):
        print(tag,[(hex(m.start()),u(m.start()+1)) for m in re.finditer(re.escape(tag),data) if m.start()+5<=len(data) and 10<u(m.start()+1)<20000][:20])


def compressed(data):
    for m in re.finditer(b"\x78[\x01\x5e\x9c\xda]",data):
        if not 0x68a000<m.start()<0x697000: continue
        try:
            z=zlib.decompress(data[m.start():m.start()+200000])
        except: continue
        print(f"{m.start():x} {len(z)} {z[:120]!r}")
        if b"QtQuick" in z:
            print(z.decode("utf8","replace"))


def plts(data):
    import io
    e=ELFFile(io.BytesIO(data))
    sym=e.get_section_by_name(".dynsym")
    rel=e.get_section_by_name(".rel.plt")
    for j,r in enumerate(rel.iter_relocations()):
        s=sym.get_symbol(r.entry.r_info_sym)
        if "ResourceData" in s.name:
            print(j,hex(0x36f34+20+12*j),s.name)


def registrations(data):
    for i in range(0x10bc14,0x10cc00,0x6c):
        if data[i:i+4] != bytes.fromhex("80b56f46"): continue
        vals=[]
        for off,pc in ((0x50,0x14),(0x54,0x18),(0x58,0x18)):
            p=i+off
            v=struct.unpack_from("<I",data,p)[0]
            vals.append(i+pc+v)
        print(f"{i:x} {vals}")


def rcc(data):
    tree=0x68937d; names=0x689647; payload=0x68a2dd
    def u(p): return struct.unpack_from(">I",data,p)[0]
    def h(p): return struct.unpack_from(">H",data,p)[0]
    def name(off):
        n=h(names+off); raw=data[names+off+6:names+off+6+n*2]
        return raw.decode("utf-16be")
    def walk(idx,path):
        p=tree+idx*14
        no,flags= u(p),u(p+4)
        if flags & 2:
            count=u(p+8); child=u(p+12)
            for j in range(count): walk(child+j,path)
        elif flags & 1:
            country=h(p+4); lang=h(p+6); off=u(p+8)
            print(f"{path}: node={p:x} data={payload+off:x} country={country} lang={lang} head={data[payload+off:payload+off+12].hex()}")
        else:
            noff=u(p+8); walk_name=name(noff); walk(idx+1,path+"/"+walk_name) if False else None
        if not flags & 2 and not flags & 1:
            print("other",idx,hex(flags),path)
    # Qt5 tree: name offset, flags, child count/offset or data offset; 14 bytes
    for i in range(100):
        p=tree+i*14
        if p+14>len(data): break
        a,b,c= u(p),h(p+4),u(p+10)
        if a>0x10000: continue
        try: n=name(a)
        except: continue
        if i<20 or "Bt" in n or "sid_31" in n:
            print(f"{i} {p:x} name={n!r} flags={b:x} v={c:x} extra={u(p+6):x}")


def scanliterals(data, target):
    import io
    e=ELFFile(io.BytesIO(data)); sec=e.get_section_by_name(".text")
    lo=sec["sh_addr"]; hi=lo+sec["sh_size"]
    for i in range(lo,hi-4,2):
        if data[i+1]&0xf8 != 0x48: continue
        off=(data[i]&0xff)*4
        pool=((i+4)&~3)+off
        if pool+4>len(data): continue
        v=struct.unpack_from("<I",data,pool)[0]
        if abs((((i+4)&~3)+v)-target)<32:
            print(f"{i:x} pool={pool:x} val={v:x}")
    for i in range(lo,hi-4,2):
        if data[i:i+2] not in (b'\xdf\xf8',b'\xdf\xf8'): continue
        if data[i+1]&0xf8 != 0xf8: continue
        off=int.from_bytes(data[i+2:i+4],"little")
        if off>0x1000: continue
        pool=((i+4)&~3)+off
        if pool+4>len(data): continue
        v=struct.unpack_from("<I",data,pool)[0]
        if abs((((i+4)&~3)+v)-target)<32:
            print(f"wide {i:x} pool={pool:x} val={v:x}")


def targets(data, start, end):
    from capstone import Cs, CS_ARCH_ARM, CS_MODE_THUMB
    md=Cs(CS_ARCH_ARM,CS_MODE_THUMB); md.skipdata=True
    for i in md.disasm(data[start:end],start):
        if i.mnemonic not in ("ldr","ldr.w"): continue
        m=re.match(r"(\w+), \[pc, #(-?0x[0-9a-f]+)\]",i.op_str)
        if not m: continue
        p=((i.address+4)&~3)+int(m.group(2),0)
        if p+4>len(data): continue
        v=struct.unpack_from("<I",data,p)[0]
        for delta in (0,4,8,12):
            t=((i.address+4)&~3)+v+delta
            if 0x3c0000<t<0x405000 and data[t:t+1]!=b'\0':
                s=data[t:].split(b'\0',1)[0]
                if len(s)<100 and all(32<=x<127 for x in s):
                    print(f"{i.address:x} +{delta} {t:x} {s.decode()}")


def resources(data):
    for m in re.finditer(b"qres", data):
        o = m.start()
        if o + 16 > len(data):
            continue
        version, tree, names, flags = struct.unpack_from(">IIII", data, o + 4)
        print(f"qres={o:x} version={version} tree={tree:x} names={names:x} flags={flags:x}")
        if version != 3 or tree < 20 or tree >= len(data) or names >= len(data):
            continue
        for name in re.finditer(rb"[\x20-\x7e]{3,}", data[o+names:o+len(data)]):
            if b".qml" in name.group() or b".qm" in name.group():
                print(f" name={o+names+name.start():x} {name.group().decode()}")
        for i in range(0, 500):
            pos = o + tree + i * 14
            if pos+14 > len(data):
                break
            a,b,c,d,e=struct.unpack_from(">IHHII",data,pos)
            if a==0xffffffff and b==0xffff and c==0xffff and d==0xffffffff and e==0xffffffff:
                continue
            if d and d < len(data) and e < 0x100000:
                print(f" tree[{i}]={pos:x}: {a:x} {b:x} {c:x} {d:x} {e:x}")


if __name__ == "__main__":
    a=argparse.ArgumentParser()
    a.add_argument("name")
    a.add_argument("mode",choices=["strings","symbols","resources","bytes","offsets","dis","refs","calls","literals","qml","qm","compressed","plts","registrations","rcc","scanliterals","targets"])
    a.add_argument("args",nargs="*")
    o=a.parse_args()
    d=elf(o.name).read_bytes()
    if o.mode=="strings": strings(d,o.args[0])
    if o.mode=="symbols": symbols(d,o.args[0])
    if o.mode=="resources": resources(d)
    if o.mode=="bytes":
        s,e=(int(v,0) for v in o.args)
        for i in range(s,e,16):
            chunk=d[i:i+16]
            print(f"{i:08x} {chunk.hex(' '):48} {''.join(chr(c) if 32<=c<127 else '.' for c in chunk)}")
    if o.mode=="offsets":
        for m in re.finditer(re.escape(o.args[0].encode()),d):
            print(f"{m.start():08x}")
    if o.mode=="dis": disasm(d,*(int(v,0) for v in o.args))
    if o.mode=="refs": refs(d,int(o.args[0],0))
    if o.mode=="calls": calls(d,int(o.args[0],0))
    if o.mode=="literals": literals(d,int(o.args[0],0))
    if o.mode=="qml": qml(d,o.args[0])
    if o.mode=="qm": qm(d)
    if o.mode=="compressed": compressed(d)
    if o.mode=="plts": plts(d)
    if o.mode=="registrations": registrations(d)
    if o.mode=="rcc": rcc(d)
    if o.mode=="scanliterals": scanliterals(d,int(o.args[0],0))
    if o.mode=="targets": targets(d,*(int(v,0) for v in o.args))
