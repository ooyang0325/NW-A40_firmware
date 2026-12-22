#!/usr/bin/env python3
"""
Build an optimized NW-A40 custom firmware (NW_WM_FW.UPG) based on MrWalkman's
NW-A50 port, targeting:
  1. UI FPS & OS responsiveness (CPU hotplug/min_freq, Qt5 threaded render loop,
     reduced verbose logging I/O, Key/Display/BT nice priorities).
  2. Low playback / USB DAC / BT Receiver start latency (AdlerAlsa & UAC ALSA
     buffer_time 500ms -> 80ms, period_time 125ms -> 20ms, forced 'low' kernel
     playback latency mode, 1-period Legacy start_threshold).
"""

import gzip
import hashlib
import os
import shutil
import struct
import subprocess
import sys
import zlib

ROOT = "/Users/ooyang/Downloads/NW-A40_firmware"
MRW_IMG_DIR = os.path.join(ROOT, "extracted/mrw_a50_port/images")
OUT_DIR = os.path.join(ROOT, "optimized")
WORK_DIR = os.path.join(OUT_DIR, "work")
DEBUGFS = "/opt/homebrew/opt/e2fsprogs/sbin/debugfs"
E2FSCK = "/opt/homebrew/opt/e2fsprogs/sbin/e2fsck"

# NW-A40 UPG v2 crypto parameters (from Rockbox upgtools)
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


def thumb2_movw(rd: int, imm16: int) -> bytes:
    """Encode Thumb-2 MOVW Rd, #imm16 (T3 encoding)."""
    imm4 = (imm16 >> 12) & 0xF
    i = (imm16 >> 11) & 0x1
    imm3 = (imm16 >> 8) & 0x7
    imm8 = imm16 & 0xFF
    hw1 = 0xF240 | (i << 10) | imm4
    hw2 = (imm3 << 12) | (rd << 8) | imm8
    return struct.pack("<HH", hw1, hw2)


def thumb2_movt(rd: int, imm16: int) -> bytes:
    """Encode Thumb-2 MOVT Rd, #imm16 (T1 encoding)."""
    imm4 = (imm16 >> 12) & 0xF
    i = (imm16 >> 11) & 0x1
    imm3 = (imm16 >> 8) & 0x7
    imm8 = imm16 & 0xFF
    hw1 = 0xF2C0 | (i << 10) | imm4
    hw2 = (imm3 << 12) | (rd << 8) | imm8
    return struct.pack("<HH", hw1, hw2)


def patch_bytes(data: bytearray, offset: int, expected: bytes, replacement: bytes, label: str) -> None:
    actual = bytes(data[offset : offset + len(expected)])
    if actual != expected:
        raise RuntimeError(
            f"Patch mismatch for {label} @0x{offset:x}: expected {expected.hex()}, got {actual.hex()}"
        )
    assert len(expected) == len(replacement)
    data[offset : offset + len(replacement)] = replacement
    print(f"  [PATCH] {label} @0x{offset:x}: {expected.hex()} -> {replacement.hex()}")


def build_patched_audio_libs() -> tuple[str, str]:
    print("=== 1. Patching Audio HAL libraries (500ms -> 80ms buffer, low latency mode) ===")
    src_lib = os.path.join(ROOT, "extracted/mrw_a50_port/rootfs_system/vendor/sony/lib")
    dst_lib = os.path.join(WORK_DIR, "patched_libs")
    os.makedirs(dst_lib, exist_ok=True)

    # Target buffer_time_max clamp: 80,000 us (0x00013880) -> period_time = 20,000 us (20 ms)
    old_500001_r0 = thumb2_movw(0, 0xA121) + thumb2_movt(0, 0x0007)
    old_500000_r1 = thumb2_movw(1, 0xA120) + thumb2_movt(1, 0x0007)
    new_80001_r0 = thumb2_movw(0, 0x3881) + thumb2_movt(0, 0x0001)
    new_80000_r1 = thumb2_movw(1, 0x3880) + thumb2_movt(1, 0x0001)

    # 1a. libaudiohal-adleralsa.so (Local playback + BT Receiver output)
    adler_out = os.path.join(dst_lib, "libaudiohal-adleralsa.so")
    with open(os.path.join(src_lib, "libaudiohal-adleralsa.so"), "rb") as f:
        buf = bytearray(f.read())
    # Force ALSA mixer "playback latency" = "low" (NOP out: it eq; moveq r1, r0)
    patch_bytes(buf, 0x13632, bytes.fromhex("08bf0146"), bytes.fromhex("00bf00bf"),
                "adleralsa: force 'low' playback latency")
    # SetHwParamsAplay: clamp buffer_time to 80,000 us (80 ms) instead of 500,000 us (500 ms)
    patch_bytes(buf, 0x14EEE, old_500001_r0, new_80001_r0,
                "adleralsa: SetHwParamsAplay threshold 500001 -> 80001 us")
    patch_bytes(buf, 0x14EFA, old_500000_r1, new_80000_r1,
                "adleralsa: SetHwParamsAplay buffer_time 500000 -> 80000 us")
    # SetSwParamsLegacy: start_threshold = period_size ([r5, #0x3c]) instead of buffer_size ([r5, #0x44])
    patch_bytes(buf, 0x15D7E, bytes.fromhex("6a6c"), bytes.fromhex("ea6b"),
                "adleralsa: SetSwParamsLegacy start_threshold -> 1 period")
    with open(adler_out, "wb") as f:
        f.write(buf)

    # 1b. libaudiohal-uacalsasingletrack.so (USB DAC output)
    uac_out = os.path.join(dst_lib, "libaudiohal-uacalsasingletrack.so")
    with open(os.path.join(src_lib, "libaudiohal-uacalsasingletrack.so"), "rb") as f:
        buf = bytearray(f.read())
    patch_bytes(buf, 0x16884, old_500001_r0, new_80001_r0,
                "uacalsa: SetHwParamsAplay threshold 500001 -> 80001 us")
    patch_bytes(buf, 0x16890, old_500000_r1, new_80000_r1,
                "uacalsa: SetHwParamsAplay buffer_time 500000 -> 80000 us")
    with open(uac_out, "wb") as f:
        f.write(buf)

    return adler_out, uac_out


def build_patched_load_sony_driver() -> str:
    print("=== 2. Patching /system/bin/load_sony_driver (CPU min freq & online cores) ===")
    src = os.path.join(ROOT, "extracted/mrw_a50_port/rootfs_system/bin/load_sony_driver")
    dst = os.path.join(WORK_DIR, "load_sony_driver")
    with open(src, "r", encoding="utf-8") as f:
        txt = f.read()

    tuning_block = """
# Performance tuning: keep 2 cores online & raise minimum CPU frequency for smooth UI/audio
echo 2 > /sys/devices/system/cpu/cpufreq/hotplug/cpu_num_base 2>/dev/null
echo 2 > /sys/devices/system/cpu/cpufreq/hotplug/cpu_up_avg_times 2>/dev/null
echo 45 > /sys/devices/system/cpu/cpufreq/hotplug/cpu_up_threshold 2>/dev/null
echo 1040000 > /sys/devices/system/cpu/cpu0/cpufreq/scaling_min_freq 2>/dev/null
"""
    if "#END" in txt:
        txt = txt.replace("#END", tuning_block + "\n#END\n")
    else:
        txt += "\n" + tuning_block
    with open(dst, "w", encoding="utf-8", newline="\n") as f:
        f.write(txt)
    os.chmod(dst, 0o755)
    return dst


def build_optimized_boot_img() -> str:
    print("=== 3. Building optimized boot.img (init.rc & init.hagoromo.rc) ===")
    src_boot = os.path.join(MRW_IMG_DIR, "boot.img")
    with open(src_boot, "rb") as f:
        raw_boot = f.read()

    assert raw_boot[:8] == b"ANDROID!"
    k_sz, k_addr, r_sz, r_addr, s_sz, s_addr, tags, page_sz = struct.unpack("<8I", raw_boot[8:40])

    def align(n: int) -> int:
        return ((n + page_sz - 1) // page_sz) * page_sz

    kernel = raw_boot[page_sz : page_sz + k_sz]
    ramdisk_mtk = raw_boot[page_sz + align(k_sz) : page_sz + align(k_sz) + r_sz]
    mtk_hdr = bytearray(ramdisk_mtk[:512])
    assert mtk_hdr[:4] == b"\x88\x16\x88\x58", "Missing MTK ramdisk header"
    orig_gz = ramdisk_mtk[512:]
    orig_cpio = gzip.decompress(orig_gz)

    # Extract cpio into a clean working directory
    rd_dir = os.path.join(WORK_DIR, "ramdisk_edit")
    if os.path.exists(rd_dir):
        shutil.rmtree(rd_dir)
    os.makedirs(rd_dir)
    subprocess.run(["cpio", "-idm", "--quiet"], input=orig_cpio, cwd=rd_dir, check=True)

    # Patch init.rc
    init_rc_path = os.path.join(rd_dir, "init.rc")
    with open(init_rc_path, "r", encoding="utf-8") as f:
        init_rc = f.read()

    old_hotplug = (
        '    write /sys/devices/system/cpu/cpufreq/hotplug/cpu_up_avg_times "20"\n'
        '    write /sys/devices/system/cpu/cpufreq/hotplug/cpu_up_threshold "96"'
    )
    new_hotplug = (
        '    write /sys/devices/system/cpu/cpufreq/hotplug/cpu_up_avg_times "2"\n'
        '    write /sys/devices/system/cpu/cpufreq/hotplug/cpu_up_threshold "45"\n'
        '    write /sys/devices/system/cpu/cpufreq/hotplug/cpu_num_base "2"\n'
        '    write /sys/devices/system/cpu/cpu0/cpufreq/scaling_min_freq "1040000"'
    )
    assert old_hotplug in init_rc, "Hotplug lines not found in init.rc"
    init_rc = init_rc.replace(old_hotplug, new_hotplug, 1)

    old_syslog = 'service icx_syslog /system/xbin/icx_syslog -n 32 -l 6 -d "/emmc@var"'
    new_syslog = 'service icx_syslog /system/xbin/icx_syslog -n 16 -l 3 -d "/emmc@var"'
    assert old_syslog in init_rc, "icx_syslog line not found in init.rc"
    init_rc = init_rc.replace(old_syslog, new_syslog, 1)

    with open(init_rc_path, "w", encoding="utf-8", newline="\n") as f:
        f.write(init_rc)
    print("  [PATCH] init.rc: CPU hotplug (avg=2, thr=45, base=2, min_freq=1040MHz) + icx_syslog -l 3")

    # Patch init.hagoromo.rc
    hago_rc_path = os.path.join(rd_dir, "init.hagoromo.rc")
    with open(hago_rc_path, "r", encoding="utf-8") as f:
        hago_rc = f.read()

    old_qt = " export QT_QPA_EGLFS_HIDECURSOR 1"
    new_qt = (
        " export QT_QPA_EGLFS_HIDECURSOR 1\n"
        " export QSG_RENDER_LOOP threaded\n"
        " export QT_QPA_EGLFS_SWAPINTERVAL 1"
    )
    assert old_qt in hago_rc, "QT_QPA_EGLFS_HIDECURSOR not found in init.hagoromo.rc"
    hago_rc = hago_rc.replace(old_qt, new_qt, 1)

    # Reduce excessive PST_LOG verbosity (8/6 -> 3 = error only)
    for var in [
        "PST_LOG_UDAP", "PST_LOG_UHCS", "PST_LOG_UDCS", "PST_LOG_PLYRSRVC",
        "PST_LOG_MDSTRSRV", "PST_LOG_ONEP", "PST_LOG_SS", "PST_LOG_AHAL",
        "PST_LOG_NC", "PST_LOG_VOL", "PST_LOG_CMGR", "PST_LOG_RDAE",
        "PST_LOG_FMGR", "PST_LOG_PMGR", "PST_LOG_PWMG", "PST_LOG_UMGR",
        "PST_LOG_SMGR", "PST_LOG_BT",
    ]:
        hago_rc = hago_rc.replace(f" setenv {var} 8", f" setenv {var} 3")
        hago_rc = hago_rc.replace(f" setenv {var} 6", f" setenv {var} 3")

    # Boost KeyService/DisplayService (hagoromo6) & BtPlayerService (hagoromo27) priority
    old_h6 = "service hagoromo6 /bin/logwrapper /system/vendor/sony/bin/hagodaemon WMPortService KeyService ConfigurationService DisplayService userAndGroup=system,system capabilities=1,12 sub_sm"
    new_h6 = "service hagoromo6 /bin/logwrapper /system/vendor/sony/bin/hagodaemon WMPortService KeyService ConfigurationService DisplayService userAndGroup=system,system capabilities=1,12 nice=-5 sub_sm"
    assert old_h6 in hago_rc
    hago_rc = hago_rc.replace(old_h6, new_h6, 1)

    old_h27 = "service hagoromo27 /bin/logwrapper /system/vendor/sony/bin/hagodaemon BtCommonService BtTransmitterService BtBleCommonService BtBleRemoteService BtPlayerService capabilities=23 sub_sm"
    new_h27 = "service hagoromo27 /bin/logwrapper /system/vendor/sony/bin/hagodaemon BtCommonService BtTransmitterService BtBleCommonService BtBleRemoteService BtPlayerService capabilities=23 nice=-10 sub_sm"
    assert old_h27 in hago_rc
    hago_rc = hago_rc.replace(old_h27, new_h27, 1)

    with open(hago_rc_path, "w", encoding="utf-8", newline="\n") as f:
        f.write(hago_rc)
    print("  [PATCH] init.hagoromo.rc: QSG_RENDER_LOOP=threaded, SWAPINTERVAL=1, PST_LOG=3, Key/Display/BT nice boost")

    # Repack cpio (newc format) -> gzip -> MTK 512B header
    file_list = subprocess.run(["find", "."], cwd=rd_dir, capture_output=True, check=True).stdout
    new_cpio = subprocess.run(
        ["cpio", "-o", "-H", "newc", "--quiet"], input=file_list, cwd=rd_dir, capture_output=True, check=True
    ).stdout
    new_gz = gzip.compress(new_cpio, compresslevel=9)
    struct.pack_into("<I", mtk_hdr, 4, len(new_gz))
    new_ramdisk = bytes(mtk_hdr) + new_gz

    # Rebuild Android boot.img header with updated ramdisk size & SHA1 id
    hdr = bytearray(raw_boot[:page_sz])
    struct.pack_into("<I", hdr, 16, len(new_ramdisk))
    sha = hashlib.sha1()
    sha.update(kernel)
    sha.update(struct.pack("<I", len(kernel)))
    sha.update(new_ramdisk)
    sha.update(struct.pack("<I", len(new_ramdisk)))
    sha.update(struct.pack("<I", s_sz))
    hdr[576:596] = sha.digest()

    out_boot = os.path.join(OUT_DIR, "boot.img")
    with open(out_boot, "wb") as f:
        f.write(hdr)
        f.write(kernel)
        f.write(b"\x00" * (align(len(kernel)) - len(kernel)))
        f.write(new_ramdisk)
        f.write(b"\x00" * (align(len(new_ramdisk)) - len(new_ramdisk)))
    print(f"  [OK] boot.img rebuilt: {os.path.getsize(out_boot)} bytes")
    return out_boot


def build_optimized_system_img(adler_so: str, uac_so: str, load_drv: str) -> str:
    print("=== 4. Patching system.img in-place via debugfs (preserves all perms/symlinks/inodes) ===")
    src_sys = os.path.join(MRW_IMG_DIR, "system.img")
    out_sys = os.path.join(OUT_DIR, "system.img")
    shutil.copy2(src_sys, out_sys)

    # Replace files in-place while preserving mode/uid/gid
    cmds = f"""
rm bin/load_sony_driver
write {load_drv} bin/load_sony_driver
set_inode_field bin/load_sony_driver mode 0100755
set_inode_field bin/load_sony_driver uid 0
set_inode_field bin/load_sony_driver gid 2000

rm vendor/sony/lib/libaudiohal-adleralsa.so
write {adler_so} vendor/sony/lib/libaudiohal-adleralsa.so
set_inode_field vendor/sony/lib/libaudiohal-adleralsa.so mode 0100644
set_inode_field vendor/sony/lib/libaudiohal-adleralsa.so uid 0
set_inode_field vendor/sony/lib/libaudiohal-adleralsa.so gid 0

rm vendor/sony/lib/libaudiohal-uacalsasingletrack.so
write {uac_so} vendor/sony/lib/libaudiohal-uacalsasingletrack.so
set_inode_field vendor/sony/lib/libaudiohal-uacalsasingletrack.so mode 0100644
set_inode_field vendor/sony/lib/libaudiohal-uacalsasingletrack.so uid 0
set_inode_field vendor/sony/lib/libaudiohal-uacalsasingletrack.so gid 0
"""
    res = subprocess.run([DEBUGFS, "-w", out_sys], input=cmds.encode(), capture_output=True, check=True)
    if res.stderr:
        print(res.stderr.decode("utf-8", "replace").strip())

    # Verify ext4 filesystem integrity
    chk = subprocess.run([E2FSCK, "-fn", out_sys], capture_output=True)
    print("  [e2fsck]", chk.stdout.decode("utf-8", "replace").strip().replace("\n", " | "))
    if chk.returncode != 0:
        raise RuntimeError(f"e2fsck failed with code {chk.returncode}: {chk.stderr.decode()}")
    return out_sys


def compress_fwpup_z(in_path: str) -> tuple[bytes, int, str]:
    """Compress raw image into Sony fwpup -z chunked-zlib format (4096-byte blocks)."""
    chunks = []
    h = hashlib.md5()
    total_sz = 0
    with open(in_path, "rb") as f:
        while True:
            blk = f.read(4096)
            if not blk:
                break
            total_sz += len(blk)
            h.update(blk)
            comp = zlib.compress(blk, level=9)
            chunks.append(struct.pack("<I", len(comp)) + comp)
    payload = b"".join(chunks)
    # Pad entry size to 4096-byte multiple (matches UPG v2 convention)
    pad = (-len(payload)) % 4096
    return payload + b"\x00" * pad, total_sz, h.hexdigest()


def pack_upg(entries: list[bytes], out_path: str) -> None:
    key, sig = get_nwa40_keysig()
    nr = len(entries)
    hdr = sig + struct.pack("<IIII", nr, 0, 0, 0)
    # Offset of first entry: 16 (MD5) + 32 (header) + 16 * nr (entry table)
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


def verify_upg(upg_path: str, expected_boot_md5: str, expected_sys_md5: str) -> None:
    print("=== 6. Round-trip verification of optimized NW_WM_FW.UPG ===")
    key, sig = get_nwa40_keysig()
    with open(upg_path, "rb") as f:
        buf = f.read()
    assert buf[:16] == hashlib.md5(buf[16:]).digest(), "UPG MD5 mismatch!"
    hdr = aes_crypt("ecb", False, key, None, buf[16:48])
    assert hdr[:16] == sig, "UPG signature mismatch!"
    nr = struct.unpack("<I", hdr[16:20])[0]
    assert nr == 4, f"Expected 4 entries, got {nr}"
    tbl = aes_crypt("ecb", False, key, None, buf[48 : 48 + 16 * nr])

    def dec_entry(i: int) -> bytes:
        off, sz, _, _ = struct.unpack("<4I", tbl[i * 16 : (i + 1) * 16])
        aligned = (sz + 15) & ~15
        return aes_crypt("cbc", False, key, AES_IV, buf[off : off + aligned])[:sz]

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

    script = dec_entry(0).rstrip(b"\x00").decode()
    md5txt = dec_entry(1).rstrip(b"\x00").decode()
    b_sz, b_md5 = decomp_z_md5(dec_entry(2))
    s_sz, s_md5 = decomp_z_md5(dec_entry(3))
    assert b_md5 == expected_boot_md5, f"boot.img MD5 mismatch: {b_md5} != {expected_boot_md5}"
    assert s_md5 == expected_sys_md5, f"system.img MD5 mismatch: {s_md5} != {expected_sys_md5}"
    assert f"{b_sz} {b_md5} index_2.bin" in md5txt
    assert f"{s_sz} {s_md5} index_3.bin" in md5txt
    assert script.startswith("#!/bin/sh")
    print(f"  [VERIFIED] UPG MD5 OK, Sig OK, boot.img ({b_sz} B, {b_md5}) OK, system.img ({s_sz} B, {s_md5}) OK!")


def main() -> None:
    os.makedirs(WORK_DIR, exist_ok=True)
    adler_so, uac_so = build_patched_audio_libs()
    load_drv = build_patched_load_sony_driver()
    boot_img = build_optimized_boot_img()
    sys_img = build_optimized_system_img(adler_so, uac_so, load_drv)

    print("=== 5. Compressing boot.img & system.img and packing NW_WM_FW.UPG ===")
    boot_z, boot_sz, boot_md5 = compress_fwpup_z(boot_img)
    print(f"  boot.img   : {boot_sz} -> {len(boot_z)} bytes (md5={boot_md5})")
    sys_z, sys_sz, sys_md5 = compress_fwpup_z(sys_img)
    print(f"  system.img : {sys_sz} -> {len(sys_z)} bytes (md5={sys_md5})")

    update_script = (
        "#!/bin/sh\n"
        "# NW-A40 Performance & Low-Latency Optimization Update (boot + system only)\n"
        "A_PART=/dev/block/mmcblk0p8\n"
        "F_PART=/dev/block/mmcblk0p19\n"
        "A_SIZE_HEX=`cat /proc/dumchar_info | busybox grep -w $A_PART | busybox awk '{print $2}'`\n"
        "A_SIZE=`echo $(($A_SIZE_HEX))`\n"
        "F_SIZE_HEX=`cat /proc/dumchar_info | busybox grep -w $F_PART | busybox awk '{print $2}'`\n"
        "F_SIZE=`echo $(($F_SIZE_HEX))`\n\n"
        "cat md5.txt.0 | /xbin/busybox grep index_2.bin > md5.txt\n"
        "/bin/dd if=/dev/zero of=$A_PART bs=32768 count=`busybox expr $A_SIZE / 32768`\n"
        "fwpup -z -f /contents/NW_WM_FW.UPG -2 $A_PART\n\n"
        "cat md5.txt.0 | /xbin/busybox grep index_3.bin > md5.txt\n"
        "/bin/dd if=/dev/zero of=$F_PART bs=32768 count=`busybox expr $F_SIZE / 32768`\n"
        "fwpup -z -f /contents/NW_WM_FW.UPG -3 $F_PART\n\n"
        "rm /contents/NW_WM_FW.UPG\n"
        "sync\n"
        "sync\n"
        "exit 0\n"
    ).encode("ascii")
    update_script += b"\x00" * (4096 - len(update_script))

    md5_txt = (
        f"{boot_sz} {boot_md5} index_2.bin\r\n"
        f"{sys_sz} {sys_md5} index_3.bin\r\n"
    ).encode("ascii")
    md5_txt += b"\x00" * (4096 - len(md5_txt))

    upg_out = os.path.join(OUT_DIR, "NW_WM_FW.UPG")
    pack_upg([update_script, md5_txt, boot_z, sys_z], upg_out)
    verify_upg(upg_out, boot_md5, sys_md5)


if __name__ == "__main__":
    main()
