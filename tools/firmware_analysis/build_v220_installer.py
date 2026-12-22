#!/usr/bin/env python3
"""
Build NW-A40 Firmware v2.20 (v2.11 + Milestone 1: BT DSP Unlock & LDAC HQ)
- Base: optimized_v2_11/boot.img & optimized_v2_11/system.img
- Patches in system.img (in-place, exact length preserved):
    1. /vendor/sony/lib/libSoundServiceFw.so  (M1 --bt-dsp stacked on v2.11)
    2. /vendor/sony/lib/libBtTransmitterService.so (M1 --ldac-hq)
    3. /vendor/sony/lib/libBtMw.so            (M1 --ldac-hq)
    4. /build.prop                            (2.11 -> 2.20)
- Packs 4096-byte-aligned full-partition UPG and UAC-safe IExpress single-file .exe installer.
"""

from __future__ import annotations

import hashlib
import json
import os
import shutil
import struct
import subprocess
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "firmware_analysis"))
sys.path.insert(0, str(ROOT / "tools" / "firmware_analysis" / "m1_bt_dsp"))
sys.path.insert(0, str(ROOT))

from dissect.extfs import ExtFS

import build_v211_installer as b211
import patch_m1_bt_dsp as m1

from build_adb_diagnostic_updater import TEMPLATE, TEMPLATE_UPG_SHA256, TEMPLATE_XML_SHA256, read_checked_upg
from build_final_exe_installer import write_across_spans
from build_integrated_candidate import IMAGE_SIZE, digest, file_digest, validate_spans, verify_unchanged
from build_system_updater import compress_system, replace_system_md5, verify_compressed_system
from build_windows_full import pack_upg

VERSION = "2.20"
BASE_DIR = ROOT / "optimized_v2_11"
OUT_IMG_DIR = ROOT / "optimized_v2_20"
OUT_WIN_DIR = ROOT / "windows_full_v2_20"
OUT_EXE = ROOT / f"NW-A40_v{VERSION}_BT_DSP_Installer.exe"
BLOCK_SIZE = 4096


def parse_ext4_spans(inode) -> list[tuple[int, int]]:
    """Extract (byte_offset, byte_length) spans for an ext4 extent-based inode."""
    ib = inode.inode.i_block
    magic, entries, _max, depth = struct.unpack_from("<HHHH", ib, 0)
    if magic != 0xF30A or depth != 0:
        raise ValueError(f"Unsupported extent header magic=0x{magic:x} depth={depth}")
    size = inode.inode.i_size_lo
    spans: list[tuple[int, int]] = []
    remaining = size
    for i in range(entries):
        _ee_block, ee_len, ee_start_hi, ee_start_lo = struct.unpack_from("<IHHI", ib, 12 + i * 12)
        if ee_len > 32768:
            raise ValueError("Uninitialized extent not supported")
        phys_block = (ee_start_hi << 32) | ee_start_lo
        run_bytes = min(ee_len * BLOCK_SIZE, remaining)
        start = phys_block * BLOCK_SIZE
        spans.append((start, start + run_bytes))
        remaining -= run_bytes
    if remaining != 0:
        raise ValueError(f"Extent length mismatch, remaining={remaining}")
    return spans


def apply_byte_patches(data: bytes, patches) -> bytes:
    buf = bytearray(data)
    for item in patches:
        if len(item.old) != len(item.new):
            raise ValueError(f"Length mismatch in patch {item.label}")
        actual = bytes(buf[item.offset : item.offset + len(item.old)])
        if actual != item.old:
            raise ValueError(
                f"Precondition failed at 0x{item.offset:x} ({item.label}): "
                f"got {actual.hex()} expected {item.old.hex()}"
            )
        buf[item.offset : item.offset + len(item.new)] = item.new
    return bytes(buf)


def patch_build_prop_220(original: bytes) -> bytes:
    if b"ro.sony.version=2.11" not in original or b"ro.sony.swid=03.01.E.2.11.00" not in original:
        raise ValueError("Expected v2.11 version strings in /build.prop")
    patched = original.replace(b"ro.sony.version=2.11", b"ro.sony.version=2.20")
    patched = patched.replace(b"ro.sony.swid=03.01.E.2.11.00", b"ro.sony.swid=03.01.E.2.20.00")
    if len(patched) != len(original):
        raise ValueError("/build.prop size changed")
    return patched


def build_v220_images():
    print(f"=== 1. Building optimized_v2_20/ (v2.11 + M1 --bt-dsp --ldac-hq) ===")
    if OUT_IMG_DIR.exists():
        raise FileExistsError(f"Refusing to overwrite existing directory: {OUT_IMG_DIR}")

    base_sys = BASE_DIR / "system.img"
    base_boot = BASE_DIR / "boot.img"
    if not base_sys.is_file() or not base_boot.is_file():
        raise FileNotFoundError("Missing optimized_v2_11 base images")

    targets = [
        ("/vendor/sony/lib/libSoundServiceFw.so", m1.PATCHES["bt-dsp"][m1.SOUND]),
        ("/vendor/sony/lib/libBtTransmitterService.so", m1.PATCHES["ldac-hq"][m1.TX]),
        ("/vendor/sony/lib/libBtMw.so", m1.PATCHES["ldac-hq"][m1.MW]),
        ("/build.prop", None),
    ]

    with base_sys.open("rb") as src:
        fs = ExtFS(src)
        entries = []
        originals = []
        for path, _ in targets:
            inode = fs.get(path)
            spans = parse_ext4_spans(inode)
            entries.append((path, spans))
            originals.append(inode.open().read())

    all_spans = [sp for _, spans in entries for sp in spans]
    validate_spans(all_spans, IMAGE_SIZE)

    replacements = []
    file_hashes = {}
    for (path, patches), orig in zip(targets, originals):
        if patches is not None:
            repl = apply_byte_patches(orig, patches)
        else:
            repl = patch_build_prop_220(orig)
        if len(repl) != len(orig):
            raise ValueError(f"Size changed for {path}")
        replacements.append(repl)
        sha = digest(repl)
        file_hashes[path] = sha
        print(f"  [OK] {path}: {sha}")

    OUT_IMG_DIR.mkdir()
    sys_path = OUT_IMG_DIR / "system.img"
    with base_sys.open("rb") as src, sys_path.open("xb") as dst:
        shutil.copyfileobj(src, dst, 1024 * 1024)
        for (_, spans), repl in zip(entries, replacements):
            write_across_spans(dst, spans, repl)
        dst.flush()
        os.fsync(dst.fileno())

    with base_sys.open("rb") as src, sys_path.open("rb") as dst:
        verify_unchanged(src, dst, all_spans, IMAGE_SIZE)
        dst.seek(0)
        fs_out = ExtFS(dst)
        for path, expected_sha in file_hashes.items():
            readback = fs_out.get(path).open().read()
            if digest(readback) != expected_sha:
                raise ValueError(f"ExtFS readback hash mismatch for {path}")

    sys_sha = file_digest(sys_path)
    print(f"  [VERIFIED] {sys_path} SHA-256={sys_sha}")

    boot_path = OUT_IMG_DIR / "boot.img"
    shutil.copy2(base_boot, boot_path)
    boot_sha = file_digest(boot_path)
    print(f"  [VERIFIED] {boot_path} (inherited from v2.11) SHA-256={boot_sha}")

    manifest = {
        "version": VERSION,
        "base_version": "2.11",
        "m1_flags": ["bt-dsp", "ldac-hq"],
        "system_image_sha256": sys_sha,
        "boot_image_sha256": boot_sha,
        "files": file_hashes,
    }
    (OUT_IMG_DIR / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    return sys_path, sys_sha, boot_path, boot_sha, file_hashes


def build_v220_windows_folder(sys_path: Path, sys_sha: str, boot_path: Path, boot_sha: str, file_hashes: dict):
    print(f"=== 2. Building {OUT_WIN_DIR.name}/ (full-partition UPG) ===")
    if OUT_WIN_DIR.exists():
        raise FileExistsError(f"Refusing to overwrite existing directory: {OUT_WIN_DIR}")

    source_upg = TEMPLATE / "Data" / "Device" / "NW_WM_FW.UPG"
    source_xml = TEMPLATE / "Data" / "Device" / "SWUpdate.xml"
    if file_digest(source_upg) != TEMPLATE_UPG_SHA256 or file_digest(source_xml) != TEMPLATE_XML_SHA256:
        raise ValueError("Unexpected v2 updater template")

    entries = read_checked_upg(source_upg)
    if len(entries) != 10:
        raise ValueError("Unexpected UPG entry count")

    boot_bytes = boot_path.read_bytes()
    entries[2], boot_len, boot_md5, actual_boot_sha = b211.compress_upg_chunked(boot_bytes)
    if actual_boot_sha != boot_sha:
        raise ValueError("Compressed boot.img identity mismatch")
    entries[1] = b211.replace_md5_entry(entries[1], "index_2.bin", f"{boot_len} {boot_md5} index_2.bin")

    with sys_path.open("rb") as src:
        entries[6], total, sys_md5, actual_sys_sha = compress_system(src)
    if total != IMAGE_SIZE or actual_sys_sha != sys_sha:
        raise ValueError("Compressed system.img identity mismatch")
    entries[1] = replace_system_md5(entries[1], f"{IMAGE_SIZE} {sys_md5} index_6.bin")

    def exclude_upg(directory, names):
        return {"NW_WM_FW.UPG"} if Path(directory) == source_upg.parent else set()

    shutil.copytree(TEMPLATE, OUT_WIN_DIR, ignore=exclude_upg)
    xml_path = OUT_WIN_DIR / "Data" / "Device" / "SWUpdate.xml"
    xml = xml_path.read_bytes()
    old_ver = b"<Version>2.00</Version>"
    if xml.count(old_ver) != 1:
        raise ValueError("Unexpected SWUpdate.xml version tag")
    xml_path.write_bytes(xml.replace(old_ver, f"<Version>{VERSION}</Version>".encode("ascii"), 1))

    target_upg = OUT_WIN_DIR / "Data" / "Device" / "NW_WM_FW.UPG"
    pack_upg(entries, str(target_upg))

    recovered = read_checked_upg(target_upg)
    if recovered != entries:
        raise ValueError("UPG round-trip verification failed")
    if b211.decompress_upg_chunked(recovered[2]) != boot_bytes:
        raise ValueError("Compressed boot.img round-trip verification failed")
    with sys_path.open("rb") as src:
        ver_total, ver_md5, ver_sha = verify_compressed_system(recovered[6], src)
    if (ver_total, ver_md5, ver_sha) != (IMAGE_SIZE, sys_md5, sys_sha):
        raise ValueError("Compressed system.img round-trip verification failed")

    upg_sha = file_digest(target_upg)
    print(f"  [VERIFIED] {target_upg} SHA-256={upg_sha}")
    manifest = {
        "version": VERSION,
        "boot_image_sha256": boot_sha,
        "boot_image_md5": boot_md5,
        "system_image_sha256": sys_sha,
        "system_image_md5": sys_md5,
        "upg_sha256": upg_sha,
        "files": file_hashes,
    }
    (OUT_WIN_DIR / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    return upg_sha


def build_v220_sfx_exe():
    print(f"=== 3. Packaging {OUT_EXE.name} via IExpress ===")
    if OUT_EXE.exists():
        raise FileExistsError(f"Refusing to overwrite existing installer: {OUT_EXE}")

    stage_dir = OUT_IMG_DIR / "sfx_stage"
    stage_dir.mkdir(exist_ok=True)
    payload_zip = stage_dir / "payload.zip"
    run_cmd = stage_dir / "run.cmd"
    sed_file = stage_dir / "installer.sed"

    with zipfile.ZipFile(payload_zip, "w", compression=zipfile.ZIP_STORED) as zf:
        for file_path in sorted(OUT_WIN_DIR.rglob("*")):
            if file_path.is_file() and file_path.name not in ("manifest.json", ".DS_Store", "._.DS_Store"):
                rel = file_path.relative_to(OUT_WIN_DIR)
                zf.write(file_path, arcname=str(rel))

    run_cmd.write_text(
        "@echo off\r\n"
        "setlocal\r\n"
        "cd /d \"%~dp0\"\r\n"
        f"set \"WORK=%TEMP%\\NW_A40_FW_v{VERSION}\"\r\n"
        "if exist \"%WORK%\" rmdir /s /q \"%WORK%\" 2>nul\r\n"
        "mkdir \"%WORK%\" 2>nul\r\n"
        "tar -xf payload.zip -C \"%WORK%\"\r\n"
        "if errorlevel 1 (\r\n"
        "  powershell -NoProfile -Command \"Expand-Archive -LiteralPath 'payload.zip' -DestinationPath $env:WORK -Force\"\r\n"
        ")\r\n"
        "if not exist \"%WORK%\\Data\\Device\\SWUpdate.xml\" exit /b 1\r\n"
        "cd /d \"%WORK%\"\r\n"
        "powershell -NoProfile -Command \"$p = Start-Process -FilePath ($env:WORK + '\\SoftwareUpdateTool.exe') -WorkingDirectory $env:WORK -PassThru; if ($p) { $p.WaitForExit() }\"\r\n"
        "rmdir /s /q \"%WORK%\" 2>nul\r\n"
        "endlocal\r\n",
        encoding="ascii",
    )

    sed_content = (
        "[Version]\r\n"
        "Class=IEXPRESS\r\n"
        "SEDVersion=3\r\n"
        "[Options]\r\n"
        "PackagePurpose=InstallApp\r\n"
        "ShowInstallProgramWindow=0\r\n"
        "HideExtractAnimation=0\r\n"
        "UseLongFileName=1\r\n"
        "InsideCompressed=0\r\n"
        "CAB_FixedSize=0\r\n"
        "CAB_ResvCodeSigning=0\r\n"
        "RebootMode=N\r\n"
        "InstallPrompt=\r\n"
        "DisplayLicense=\r\n"
        "FinishMessage=\r\n"
        f"TargetName={OUT_EXE}\r\n"
        f"FriendlyName=NW-A40 v{VERSION} BT DSP + LDAC HQ Firmware Installer\r\n"
        "AppLaunched=cmd.exe /c run.cmd\r\n"
        "PostInstallCmd=<None>\r\n"
        "AdminQuietInstCmd=\r\n"
        "UserQuietInstCmd=\r\n"
        "SourceFiles=SourceFiles\r\n"
        "[Strings]\r\n"
        "FILE0=\"payload.zip\"\r\n"
        "FILE1=\"run.cmd\"\r\n"
        "[SourceFiles]\r\n"
        f"SourceFiles0={stage_dir}\r\n"
        "[SourceFiles0]\r\n"
        "%FILE0%=\r\n"
        "%FILE1%=\r\n"
    )
    sed_file.write_text(sed_content, encoding="ascii")

    res = subprocess.run(["iexpress.exe", "/N", "/Q", str(sed_file)], capture_output=True, text=True, check=False)
    if res.returncode != 0 or not OUT_EXE.is_file():
        raise RuntimeError(f"IExpress failed rc={res.returncode}: {res.stdout} {res.stderr}")

    shutil.rmtree(stage_dir, ignore_errors=True)
    exe_sha = file_digest(OUT_EXE)
    print(f"  [VERIFIED] {OUT_EXE} ({OUT_EXE.stat().st_size:,} bytes) SHA-256={exe_sha}")
    return exe_sha


def main():
    sys_path, sys_sha, boot_path, boot_sha, file_hashes = build_v220_images()
    upg_sha = build_v220_windows_folder(sys_path, sys_sha, boot_path, boot_sha, file_hashes)
    exe_sha = build_v220_sfx_exe()
    print("\n=== v2.20 BUILD COMPLETE ===")
    print(f"system.img SHA-256: {sys_sha}")
    print(f"boot.img   SHA-256: {boot_sha}")
    print(f"UPG        SHA-256: {upg_sha}")
    print(f"EXE        SHA-256: {exe_sha}")


if __name__ == "__main__":
    main()
