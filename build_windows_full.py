#!/usr/bin/env python3
"""
Package full-partition Windows flashable folders (SoftwareUpdateTool.exe + Data/)
for both:
  - windows_full_v1_optimized  (Performance + Low-Latency, Version 1.99)
  - windows_full_v2_features   (Performance + Low-Latency + 10-Band EQ / Tone Control / Source Direct, Version 2.00)

Reuses the verified boot.img and system.img from optimized/ and optimized_v2_features/,
combined with all remaining partitions (secro, logo, tz, cm4, option_p26, fwup_bg.dat)
and full-partition update script from MrWalkman's NW-A50 port.
"""

import hashlib
import os
import shutil
import struct
import subprocess
import zlib

ROOT = "/Users/ooyang/Downloads/NW-A40_firmware"
MRW_UPG_DIR = os.path.join(ROOT, "extracted/mrw_a50_port/upg")
MRW_ZIP = os.path.join(ROOT, "NW-A40-V1_02_(MRW)_08.02.zip")

NW_A40_KAS = bytes.fromhex("a0d2b1317794074aff77dd2afb9c7aa6b28d6cf24a5e5eb60df87a87eb562de5")
AES_PASSKEY = b"9cc4419c8bef488c"
AES_IV = b"6063ce1efa1d543a"


def aes_crypt(mode: str, encrypt: bool, key: bytes, iv: bytes | None, data: bytes) -> bytes:
    cmd = ["openssl", "enc", f"-aes-128-{mode}", "-e" if encrypt else "-d", "-nopad", "-K", key.hex()]
    if iv is not None:
        cmd += ["-iv", iv.hex()]
    return subprocess.run(cmd, input=data, capture_output=True, check=True).stdout


def get_nwa40_keysig() -> tuple[bytes, bytes]:
    keysig = aes_crypt("cbc", False, AES_PASSKEY, AES_IV, NW_A40_KAS)
    return keysig[:16], keysig[16:32]


def read_upg_entries(upg_path: str) -> list[bytes]:
    key, sig = get_nwa40_keysig()
    with open(upg_path, "rb") as f:
        buf = f.read()
    assert buf[:16] == hashlib.md5(buf[16:]).digest(), f"MD5 mismatch in {upg_path}"
    hdr = aes_crypt("ecb", False, key, None, buf[16:48])
    assert hdr[:16] == sig, f"Signature mismatch in {upg_path}"
    nr = struct.unpack("<I", hdr[16:20])[0]
    tbl = aes_crypt("ecb", False, key, None, buf[48 : 48 + 16 * nr])
    out = []
    for i in range(nr):
        off, sz, _, _ = struct.unpack("<4I", tbl[i * 16 : (i + 1) * 16])
        aligned = (sz + 15) & ~15
        out.append(aes_crypt("cbc", False, key, AES_IV, buf[off : off + aligned])[:sz])
    return out


def pack_upg(entries: list[bytes], out_path: str) -> None:
    key, sig = get_nwa40_keysig()
    nr = len(entries)
    hdr = sig + struct.pack("<IIII", nr, 0, 0, 0)
    cur_off = 16 + 32 + 16 * nr
    ent_table = bytearray()
    enc_bodies = []
    for raw in entries:
        sz = len(raw)
        aligned = (sz + 15) & ~15
        padded = raw + b"\x00" * (aligned - sz)
        ent_table += struct.pack("<IIII", cur_off, sz, 0, 0)
        enc_bodies.append(aes_crypt("cbc", True, key, AES_IV, padded))
        cur_off += aligned

    enc_hdr = aes_crypt("ecb", True, key, None, hdr)
    enc_tbl = aes_crypt("ecb", True, key, None, bytes(ent_table))
    body = enc_hdr + enc_tbl + b"".join(enc_bodies)
    md5_digest = hashlib.md5(body).digest()
    with open(out_path, "wb") as f:
        f.write(md5_digest + body)
    print(f"  [OK] Packed {out_path} ({len(body) + 16} bytes, MD5={md5_digest.hex()})")


def decomp_z_md5(data: bytes) -> tuple[int, str]:
    pos, h, tot = 0, hashlib.md5(), 0
    while pos + 4 <= len(data):
        clen = struct.unpack("<I", data[pos : pos + 4])[0]
        if clen == 0 or pos + 4 + clen > len(data):
            break
        dec = zlib.decompress(data[pos + 4 : pos + 4 + clen])
        h.update(dec)
        tot += len(dec)
        pos += 4 + clen
    return tot, h.hexdigest()


def extract_windows_updater_template(dst_dir: str) -> None:
    if os.path.exists(dst_dir):
        shutil.rmtree(dst_dir)
    os.makedirs(dst_dir)
    tmp_exe_dir = os.path.join(ROOT, "extracted/_win_sfx_tmp")
    shutil.rmtree(tmp_exe_dir, ignore_errors=True)
    os.makedirs(tmp_exe_dir)
    try:
        subprocess.run(["7z", "x", "-y", f"-o{tmp_exe_dir}", MRW_ZIP], check=True, stdout=subprocess.DEVNULL)
        sfx_exe = os.path.join(tmp_exe_dir, "NW-A40-V1_02_(MRW).exe")
        subprocess.run(["7z", "x", "-y", f"-o{dst_dir}", sfx_exe], check=True, stdout=subprocess.DEVNULL)
    finally:
        shutil.rmtree(tmp_exe_dir, ignore_errors=True)


def build_full_windows_pkg(label: str, src_slim_upg: str, out_folder: str, version_str: str) -> None:
    print(f"\n=== Building {label} ({out_folder}) ===")
    extract_windows_updater_template(out_folder)

    # Extract already-compressed & verified boot (entry 2) and system (entry 3) from our slim UPG
    slim_entries = read_upg_entries(src_slim_upg)
    slim_md5_lines = slim_entries[1].rstrip(b"\x00").decode().splitlines()
    boot_line = [l for l in slim_md5_lines if "index_2.bin" in l][0].strip()
    sys_line = [l for l in slim_md5_lines if "index_3.bin" in l][0].strip().replace("index_3.bin", "index_6.bin")
    boot_z = slim_entries[2]
    sys_z = slim_entries[3]

    # Load MrWalkman's full-partition entries (0, 1, 3, 4, 5, 7, 8, 9)
    def read_mrw(idx: int) -> bytes:
        with open(os.path.join(MRW_UPG_DIR, f"entry_{idx:02d}.bin"), "rb") as f:
            return f.read()

    orig_script = read_mrw(0)
    orig_md5_lines = read_mrw(1).rstrip(b"\x00").decode().splitlines()
    new_md5_lines = []
    for line in orig_md5_lines:
        s = line.strip()
        if not s:
            continue
        if s.endswith("index_2.bin"):
            new_md5_lines.append(boot_line)
        elif s.endswith("index_6.bin"):
            new_md5_lines.append(sys_line)
        else:
            new_md5_lines.append(s)
    new_md5 = ("\r\n".join(new_md5_lines) + "\r\n").encode("ascii")
    new_md5 += b"\x00" * (4096 - len(new_md5))

    full_entries = [
        orig_script,  # 0: full 8-partition update script (mmcblk0p8,p10,p12,p14,p15,p19,p21,p26 + fwup_bg.dat)
        new_md5,      # 1: md5.txt for all 7 compressed partitions
        boot_z,       # 2: optimized boot.img (mmcblk0p8)
        read_mrw(3),  # 3: A50 secro.img (mmcblk0p10)
        read_mrw(4),  # 4: A50 logo.bin (mmcblk0p12)
        read_mrw(5),  # 5: A50 tz.img (mmcblk0p14 & p15)
        sys_z,        # 6: optimized system.img (mmcblk0p19)
        read_mrw(7),  # 7: A50 cm4.bin (mmcblk0p21)
        read_mrw(8),  # 8: A50 option_p26.img (mmcblk0p26 UI resources)
        read_mrw(9),  # 9: fwup_bg.dat
    ]

    upg_path = os.path.join(out_folder, "Data/Device/NW_WM_FW.UPG")
    pack_upg(full_entries, upg_path)

    # Update SWUpdate.xml <Version>
    xml_path = os.path.join(out_folder, "Data/Device/SWUpdate.xml")
    with open(xml_path, "r", encoding="latin-1") as f:
        xml = f.read()
    assert "<Version>1.02</Version>" in xml
    xml = xml.replace("<Version>1.02</Version>", f"<Version>{version_str}</Version>", 1)
    with open(xml_path, "w", encoding="latin-1") as f:
        f.write(xml)

    # Full round-trip verification of all 10 entries & MD5s
    ver_entries = read_upg_entries(upg_path)
    assert len(ver_entries) == 10
    ver_md5_map = {}
    for line in ver_entries[1].rstrip(b"\x00").decode().splitlines():
        parts = line.strip().split()
        if len(parts) == 3:
            ver_md5_map[parts[2]] = (int(parts[0]), parts[1])
    for idx in range(2, 9):
        sz, md5 = decomp_z_md5(ver_entries[idx])
        exp_sz, exp_md5 = ver_md5_map[f"index_{idx}.bin"]
        assert sz == exp_sz and md5 == exp_md5, f"index_{idx} mismatch: {(sz, md5)} != {(exp_sz, exp_md5)}"
    print(f"  [VERIFIED] All 10 UPG entries & 7 partition MD5s verified! SWUpdate.xml Version={version_str}")


def main() -> None:
    build_full_windows_pkg(
        "v1 Optimized (Performance + Low-Latency)",
        os.path.join(ROOT, "optimized/NW_WM_FW.UPG"),
        os.path.join(ROOT, "windows_full_v1_optimized"),
        "1.99",
    )
    build_full_windows_pkg(
        "v2 Features (Performance + Low-Latency + 10-Band EQ / Tone Control / Source Direct)",
        os.path.join(ROOT, "optimized_v2_features/NW_WM_FW.UPG"),
        os.path.join(ROOT, "windows_full_v2_features"),
        "2.00",
    )


if __name__ == "__main__":
    main()
