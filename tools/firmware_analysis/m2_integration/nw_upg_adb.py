#!/usr/bin/env python3
"""Pure-Python NW-A40 UPG builder & SCSI firmware-upgrade trigger for ADB bootstrap.

Allows upgrading a stock/fresh NW-A40 (where ADB is disabled by default) over
standard USB Mass Storage without any Sony proprietary binaries or external tools.
"""

from __future__ import annotations

import ctypes
import hashlib
import os
from pathlib import Path
import struct
import sys
import time
from typing import List, Optional, Tuple

# Public Rockbox nwztools NW-A40 KAS and outer AES-128 parameters (no Sony binaries).
NW_A40_KAS = bytes.fromhex("a0d2b1317794074aff77dd2afb9c7aa6b28d6cf24a5e5eb60df87a87eb562de5")
AES_PASSKEY = b"9cc4419c8bef488c"
AES_IV = b"6063ce1efa1d543a"

# Minimal pure-Python AES-128 (ECB/CBC, no padding) for zero-dependency UPG packing.
_SBOX = (
    0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
    0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
    0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
    0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
    0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
    0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
    0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
    0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
    0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
    0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
    0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
    0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
    0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
    0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
    0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
    0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16,
)
_INV_SBOX = tuple(_SBOX.index(i) for i in range(256))
_RCON = (0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0x1b, 0x36)


def _xtime(a: int) -> int:
    return ((a << 1) ^ 0x1b) & 0xff if a & 0x80 else a << 1


def _mul(a: int, b: int) -> int:
    r = 0
    while b:
        if b & 1:
            r ^= a
        a = _xtime(a)
        b >>= 1
    return r


def _expand_key(key: bytes) -> List[bytes]:
    w = [list(key[i:i + 4]) for i in range(0, 16, 4)]
    for i in range(4, 44):
        t = w[i - 1][:]
        if i % 4 == 0:
            t = [_SBOX[t[1]] ^ _RCON[i // 4 - 1], _SBOX[t[2]], _SBOX[t[3]], _SBOX[t[0]]]
        w.append([w[i - 4][j] ^ t[j] for j in range(4)])
    return [bytes(sum(w[r:r + 4], [])) for r in range(0, 44, 4)]


def _aes_enc_block(block: bytes, rks: List[bytes]) -> bytes:
    s = [block[i] ^ rks[0][i] for i in range(16)]
    for r in range(1, 11):
        s = [_SBOX[b] for b in s]
        s = [s[0], s[5], s[10], s[15], s[4], s[9], s[14], s[3],
             s[8], s[13], s[2], s[7], s[12], s[1], s[6], s[11]]
        if r < 10:
            for c in range(0, 16, 4):
                a0, a1, a2, a3 = s[c:c + 4]
                t = a0 ^ a1 ^ a2 ^ a3
                s[c] ^= t ^ _xtime(a0 ^ a1)
                s[c + 1] ^= t ^ _xtime(a1 ^ a2)
                s[c + 2] ^= t ^ _xtime(a2 ^ a3)
                s[c + 3] ^= t ^ _xtime(a3 ^ a0)
        rk = rks[r]
        s = [s[i] ^ rk[i] for i in range(16)]
    return bytes(s)


def _aes_dec_block(block: bytes, rks: List[bytes]) -> bytes:
    s = [block[i] ^ rks[10][i] for i in range(16)]
    for r in range(9, -1, -1):
        s = [s[0], s[13], s[10], s[7], s[4], s[1], s[14], s[11],
             s[8], s[5], s[2], s[15], s[12], s[9], s[6], s[3]]
        s = [_INV_SBOX[b] for b in s]
        rk = rks[r]
        s = [s[i] ^ rk[i] for i in range(16)]
        if r > 0:
            for c in range(0, 16, 4):
                a0, a1, a2, a3 = s[c:c + 4]
                s[c] = _mul(a0, 14) ^ _mul(a1, 11) ^ _mul(a2, 13) ^ _mul(a3, 9)
                s[c + 1] = _mul(a0, 9) ^ _mul(a1, 14) ^ _mul(a2, 11) ^ _mul(a3, 13)
                s[c + 2] = _mul(a0, 13) ^ _mul(a1, 9) ^ _mul(a2, 14) ^ _mul(a3, 11)
                s[c + 3] = _mul(a0, 11) ^ _mul(a1, 13) ^ _mul(a2, 9) ^ _mul(a3, 14)
    return bytes(s)


def aes128_ecb(data: bytes, key: bytes, encrypt: bool) -> bytes:
    rks = _expand_key(key)
    fn = _aes_enc_block if encrypt else _aes_dec_block
    return b"".join(fn(data[i:i + 16], rks) for i in range(0, len(data), 16))


def aes128_cbc(data: bytes, key: bytes, iv: bytes, encrypt: bool) -> bytes:
    rks = _expand_key(key)
    out = bytearray()
    prev = iv
    for i in range(0, len(data), 16):
        blk = data[i:i + 16]
        if encrypt:
            x = bytes(a ^ b for a, b in zip(blk, prev))
            c = _aes_enc_block(x, rks)
            out.extend(c)
            prev = c
        else:
            p = _aes_dec_block(blk, rks)
            out.extend(a ^ b for a, b in zip(p, prev))
            prev = blk
    return bytes(out)


def get_nwa40_keysig() -> Tuple[bytes, bytes]:
    ks = aes128_cbc(NW_A40_KAS, AES_PASSKEY, AES_IV, encrypt=False)
    return ks[:16], ks[16:32]


def pack_upg_bytes(entries: List[bytes]) -> bytes:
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
        enc_bodies.append(aes128_cbc(padded, key, AES_IV, encrypt=True))
        cur_off += aligned
    body = aes128_ecb(hdr, key, True) + aes128_ecb(bytes(ent_table), key, True) + b"".join(enc_bodies)
    return hashlib.md5(body).digest() + body


def unpack_upg_bytes(buf: bytes) -> List[bytes]:
    key, sig = get_nwa40_keysig()
    if len(buf) < 48 or buf[:16] != hashlib.md5(buf[16:]).digest():
        raise ValueError("UPG MD5 mismatch")
    hdr = aes128_ecb(buf[16:48], key, False)
    if hdr[:16] != sig:
        raise ValueError("UPG signature mismatch")
    nr = struct.unpack("<I", hdr[16:20])[0]
    tbl = aes128_ecb(buf[48:48 + 16 * nr], key, False)
    out = []
    for i in range(nr):
        off, sz, _, _ = struct.unpack("<4I", tbl[i * 16:(i + 1) * 16])
        aligned = (sz + 15) & ~15
        out.append(aes128_cbc(buf[off:off + aligned], key, AES_IV, False)[:sz])
    return out


def build_adb_upg(script_path: Path) -> bytes:
    script = script_path.read_bytes().replace(b"\r\n", b"\n")
    if not script.startswith(b"#!/bin/sh\n") or b"\x00" in script or len(script) > 4096:
        raise ValueError(f"Invalid update script: {script_path}")
    entry0 = script + b"\x00" * (4096 - len(script))
    entry1 = b"\x00" * 4096
    return pack_upg_bytes([entry0, entry1])


def find_walkman_drives_windows() -> List[Tuple[str, str]]:
    """Return [(drive_letter, label)] for removable drives labeled WALKMAN on Windows."""
    if os.name != "nt":
        return []
    k32 = ctypes.windll.kernel32
    drives: List[Tuple[str, str]] = []
    mask = k32.GetLogicalDrives()
    for idx in range(26):
        if not (mask & (1 << idx)):
            continue
        letter = chr(ord("A") + idx)
        root = f"{letter}:\\"
        if k32.GetDriveTypeW(root) != 2:  # DRIVE_REMOVABLE
            continue
        vol = ctypes.create_unicode_buffer(261)
        if k32.GetVolumeInformationW(root, vol, 261, None, None, None, None, 0):
            if vol.value.upper() == "WALKMAN":
                drives.append((letter, vol.value))
    return drives


def _scsi_fw_upgrade_windows(drive_letter: str, flags: int) -> bool:
    """Send Sony Walkman do_fw_upgrade SCSI CDB via IOCTL_SCSI_PASS_THROUGH_DIRECT."""
    GENERIC_READ = 0x80000000
    GENERIC_WRITE = 0x40000000
    FILE_SHARE_READ = 0x00000001
    FILE_SHARE_WRITE = 0x00000002
    OPEN_EXISTING = 3
    INVALID_HANDLE_VALUE = ctypes.c_void_p(-1).value
    IOCTL_SCSI_PASS_THROUGH_DIRECT = 0x0004D014
    SCSI_IOCTL_DATA_IN = 1

    class _SPTD(ctypes.Structure):
        _fields_ = [
            ("Length", ctypes.c_ushort),
            ("ScsiStatus", ctypes.c_ubyte),
            ("PathId", ctypes.c_ubyte),
            ("TargetId", ctypes.c_ubyte),
            ("Lun", ctypes.c_ubyte),
            ("CdbLength", ctypes.c_ubyte),
            ("SenseInfoLength", ctypes.c_ubyte),
            ("DataIn", ctypes.c_ubyte),
            ("DataTransferLength", ctypes.c_uint32),
            ("TimeOutValue", ctypes.c_uint32),
            ("DataBuffer", ctypes.c_void_p),
            ("SenseInfoOffset", ctypes.c_uint32),
            ("Cdb", ctypes.c_ubyte * 16),
        ]

    class _SPTDWithSense(ctypes.Structure):
        _fields_ = [("sptd", _SPTD), ("sense", ctypes.c_ubyte * 32)]

    k32 = ctypes.windll.kernel32
    k32.CreateFileW.restype = ctypes.c_void_p
    handle = k32.CreateFileW(
        f"\\\\.\\{drive_letter}:",
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        None,
        OPEN_EXISTING,
        0,
        None,
    )
    if handle == INVALID_HANDLE_VALUE or handle is None:
        return False
    try:
        buf = (ctypes.c_ubyte * 0x80)()
        req = _SPTDWithSense()
        req.sptd.Length = ctypes.sizeof(_SPTD)
        req.sptd.CdbLength = 12
        req.sptd.SenseInfoLength = 32
        req.sptd.DataIn = SCSI_IOCTL_DATA_IN
        req.sptd.DataTransferLength = 0x80
        req.sptd.TimeOutValue = 5
        req.sptd.DataBuffer = ctypes.addressof(buf)
        req.sptd.SenseInfoOffset = _SPTDWithSense.sense.offset
        cdb = bytes([0xFC, 0x00, 0x04, ord("d"), ord("b"), ord("m"), ord("n"), 0x00, flags, 0x00, 0x00, 0x00])
        for i, b in enumerate(cdb):
            req.sptd.Cdb[i] = b
        returned = ctypes.c_uint32(0)
        ok = k32.DeviceIoControl(
            ctypes.c_void_p(handle),
            IOCTL_SCSI_PASS_THROUGH_DIRECT,
            ctypes.byref(req),
            ctypes.sizeof(req),
            ctypes.byref(req),
            ctypes.sizeof(req),
            ctypes.byref(returned),
            None,
        )
        return bool(ok) and req.sptd.ScsiStatus == 0
    finally:
        k32.CloseHandle(ctypes.c_void_p(handle))


def trigger_adb_upg_windows(script_path: Path, drive_letter: Optional[str] = None) -> bool:
    """Write NW_WM_FW.UPG to WALKMAN root and send SCSI do_fw_upgrade."""
    if drive_letter is None:
        drives = find_walkman_drives_windows()
        if not drives:
            return False
        drive_letter = drives[0][0]
    upg = build_adb_upg(script_path)
    target = Path(f"{drive_letter}:\\NW_WM_FW.UPG")
    with target.open("wb") as f:
        f.write(upg)
        f.flush()
        os.fsync(f.fileno())
    time.sleep(0.5)
    return _scsi_fw_upgrade_windows(drive_letter, 0x80) or _scsi_fw_upgrade_windows(drive_letter, 0x00)
