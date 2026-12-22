import gzip
import hashlib
import json
import os
from pathlib import Path
import shutil
import stat
import struct
import subprocess
import sys
import zipfile
import zlib

from dissect.extfs import ExtFS

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from build_adb_diagnostic_updater import TEMPLATE, TEMPLATE_UPG_SHA256, TEMPLATE_XML_SHA256, read_checked_upg
from build_final_exe_installer import EXPECTED_FINAL_HASHES, TARGET_SPECS, validate_inode_multi, write_across_spans
from build_integrated_candidate import (
    IMAGE_SIZE,
    REFERENCE_DIRECTORY,
    ROOT,
    SOURCE_IMAGE,
    SOURCE_IMAGE_SHA256,
    digest,
    file_digest,
    validate_controller,
    validate_spans,
    verify_unchanged,
)
from build_system_updater import compress_system, replace_system_md5, verify_compressed_system
from build_usb_latency_candidate import patch_library
from build_v2_repair_final import patch_player_app, patch_sound_service_fw
from build_windows_full import pack_upg


VERSION = "2.11"
OUT_IMG_DIR = ROOT / "optimized_v2_11"
OUT_WIN_DIR = ROOT / "windows_full_v2_11"
OUT_EXE = ROOT / "NW-A40_v2.11_Optimized_Installer.exe"

LOAD_DRV_SPEC = ("/bin/load_sony_driver", 179, 2854, 0x80000, [(17352, 1)])
BUILD_PROP_SPEC = ("/build.prop", 1702, 2232, 0x80080, [(50042, 1)])


def patch_build_prop(original: bytes) -> bytes:
    txt = original.decode("utf-8")
    old_ver = "ro.sony.version=1.02"
    new_ver = f"ro.sony.version={VERSION}"
    old_swid = "ro.sony.swid=03.01.E.1.02.00"
    new_swid = f"ro.sony.swid=03.01.E.{VERSION}.00"
    if len(new_ver) != len(old_ver) or len(new_swid) != len(old_swid):
        raise ValueError(f"Version {VERSION!r} must have the same length as '1.02'")
    if txt.count(old_ver) != 2 or txt.count(old_swid) != 2:
        raise ValueError("Unexpected ro.sony.version / ro.sony.swid count in build.prop")
    txt = txt.replace(old_ver, new_ver).replace(old_swid, new_swid)
    out = txt.encode("utf-8")
    if len(out) != len(original):
        raise ValueError(f"build.prop size mismatch: {len(out)} != {len(original)}")
    return out


def patch_load_sony_driver(original: bytes) -> bytes:
    txt = original.decode("utf-8")
    if "# Performance tuning:" not in txt:
        raise ValueError("Unexpected load_sony_driver content")
    core = txt.split("# Performance tuning:")[0]
    core = core.replace("FILE_PATH=/system/usr/share/audio_dac", "F=/system/usr/share/audio_dac")
    core = core.replace("$FILE_PATH", "$F")
    core_str = "\n".join(line for line in core.splitlines() if line.strip()) + "\n"

    tuning = (
        "H=/sys/devices/system/cpu/cpufreq/hotplug\n"
        "echo 2 >$H/cpu_num_base\n"
        "echo 2 >$H/cpu_up_avg_times\n"
        "echo 60 >$H/up_threshold\n"
        "echo 10 >$H/down_differential\n"
        "echo 4 >$H/sampling_down_factor\n"
        "echo 70 >$H/cpu_up_threshold\n"
        "echo 75 >$H/cpu_rush_threshold\n"
        "echo 1040000 >/sys/devices/system/cpu/cpu0/cpufreq/scaling_min_freq\n"
        "(sleep 12;for d in mmcblk0 mmcblk1;do q=/sys/block/$d/queue;"
        "[ -d $q ]&&echo deadline >$q/scheduler&&echo 512 >$q/read_ahead_kb"
        "&&echo 0 >$q/add_random&&echo 0 >$q/iostats;done;"
        "for p in /proc/[0-9]*;do [ \"$(cat $p/comm 2>/dev/null)\" = HgrmMediaPlayer ]"
        "&&busybox renice -8 -p ${p#/proc/};done)2>/dev/null &\n"
        "#END\n"
    )
    combined = core_str + tuning
    if len(combined.encode("utf-8")) > len(original):
        raise ValueError(f"load_sony_driver overflow: {len(combined)} > {len(original)}")
    pad = len(original) - len(combined.encode("utf-8"))
    if pad >= 2:
        combined = combined[:-5] + "#" + (" " * (pad - 2)) + "\n#END\n"
    elif pad == 1:
        combined = combined[:-5] + "\n#END\n"
    out = combined.encode("utf-8")
    if len(out) != len(original):
        raise ValueError(f"load_sony_driver size mismatch: {len(out)} != {len(original)}")
    return out


def parse_cpio_newc(data: bytes) -> list[tuple[dict, bytes, bytes]]:
    entries = []
    pos = 0
    while pos + 110 <= len(data):
        if data[pos : pos + 6] != b"070701":
            raise ValueError(f"Invalid cpio magic at 0x{pos:x}: {data[pos:pos+6]!r}")
        fields = [int(data[pos + 6 + i * 8 : pos + 14 + i * 8], 16) for i in range(13)]
        hdr = {
            "ino": fields[0],
            "mode": fields[1],
            "uid": fields[2],
            "gid": fields[3],
            "nlink": fields[4],
            "mtime": fields[5],
            "filesize": fields[6],
            "devmajor": fields[7],
            "devminor": fields[8],
            "rdevmajor": fields[9],
            "rdevminor": fields[10],
            "namesize": fields[11],
            "check": fields[12],
        }
        name_start = pos + 110
        name_end = name_start + hdr["namesize"]
        name = data[name_start : name_end - 1]
        data_start = (name_end + 3) & ~3
        data_end = data_start + hdr["filesize"]
        payload = data[data_start:data_end]
        entries.append((hdr, name, payload))
        pos = (data_end + 3) & ~3
        if name == b"TRAILER!!!":
            break
    return entries


def build_cpio_newc(entries: list[tuple[dict, bytes, bytes]]) -> bytes:
    out = bytearray()
    for hdr, name, payload in entries:
        h = dict(hdr)
        h["filesize"] = len(payload)
        h["namesize"] = len(name) + 1
        header_str = (
            "070701"
            f"{h['ino']:08X}{h['mode']:08X}{h['uid']:08X}{h['gid']:08X}"
            f"{h['nlink']:08X}{h['mtime']:08X}{h['filesize']:08X}"
            f"{h['devmajor']:08X}{h['devminor']:08X}{h['rdevmajor']:08X}{h['rdevminor']:08X}"
            f"{h['namesize']:08X}{h['check']:08X}"
        ).encode("ascii")
        out.extend(header_str)
        out.extend(name)
        out.append(0)
        while len(out) % 4:
            out.append(0)
        out.extend(payload)
        while len(out) % 4:
            out.append(0)
    # Pad archive to 512-byte boundary matching standard cpio
    rem = len(out) % 512
    if rem:
        out.extend(b"\x00" * (512 - rem))
    return bytes(out)


def patch_init_rc(data: bytes) -> bytes:
    txt = data.decode("utf-8")
    old_block = (
        '    write /sys/devices/system/cpu/cpufreq/hotplug/cpu_up_avg_times "2"\n'
        '    write /sys/devices/system/cpu/cpufreq/hotplug/cpu_up_threshold "45"\n'
        '    write /sys/devices/system/cpu/cpufreq/hotplug/cpu_num_base "2"\n'
        '    write /sys/devices/system/cpu/cpu0/cpufreq/scaling_min_freq "1040000"'
    )
    new_block = (
        '    write /sys/devices/system/cpu/cpufreq/hotplug/cpu_up_avg_times "2"\n'
        '    write /sys/devices/system/cpu/cpufreq/hotplug/up_threshold "60"\n'
        '    write /sys/devices/system/cpu/cpufreq/hotplug/down_differential "10"\n'
        '    write /sys/devices/system/cpu/cpufreq/hotplug/sampling_down_factor "4"\n'
        '    write /sys/devices/system/cpu/cpufreq/hotplug/cpu_up_threshold "70"\n'
        '    write /sys/devices/system/cpu/cpufreq/hotplug/cpu_rush_threshold "75"\n'
        '    write /sys/devices/system/cpu/cpufreq/hotplug/cpu_num_base "2"\n'
        '    write /sys/devices/system/cpu/cpu0/cpufreq/scaling_min_freq "1040000"\n'
        '    write /sys/module/mali/parameters/mali_debug_level "0"\n'
        '    write /sys/block/mmcblk0/queue/scheduler "deadline"\n'
        '    write /sys/block/mmcblk0/queue/read_ahead_kb "512"\n'
        '    write /sys/block/mmcblk0/queue/add_random "0"\n'
        '    write /sys/block/mmcblk0/queue/iostats "0"\n'
        '    write /proc/sys/vm/vfs_cache_pressure "50"\n'
        '    write /proc/sys/vm/dirty_background_ratio "5"\n'
        '    write /proc/sys/vm/dirty_ratio "15"\n'
        '    write /proc/sys/vm/swappiness "10"\n'
        '    write /proc/sys/kernel/sched_latency_ns "6000000"\n'
        '    write /proc/sys/kernel/sched_min_granularity_ns "750000"\n'
        '    write /proc/sys/kernel/sched_wakeup_granularity_ns "1000000"'
    )
    if txt.count(old_block) != 1:
        raise ValueError("Expected v2 hotplug block not found in init.rc")
    return txt.replace(old_block, new_block, 1).encode("utf-8")


def patch_init_hagoromo_rc(data: bytes) -> bytes:
    txt = data.decode("utf-8")
    old_qt = (
        " export QT_QPA_EGLFS_HIDECURSOR 1\n"
        " export QSG_RENDER_LOOP threaded\n"
        " export QT_QPA_EGLFS_SWAPINTERVAL 1"
    )
    new_qt = (
        " export QT_QPA_EGLFS_HIDECURSOR 1\n"
        " export QSG_RENDER_LOOP threaded\n"
        " export QT_QPA_EGLFS_SWAPINTERVAL 1\n"
        " export QSG_ATLAS_WIDTH 1024\n"
        " export QSG_ATLAS_HEIGHT 1024\n"
        " export QSG_ATLAS_SIZE_LIMIT 512"
    )
    if txt.count(old_qt) != 1:
        raise ValueError("Expected v2 Qt5 export block not found in init.hagoromo.rc")
    txt = txt.replace(old_qt, new_qt, 1)

    old_h9 = "service hagoromo9 /bin/logwrapper /system/vendor/sony/bin/hagodaemon MediaStoreService PlayerService userAndGroup=system,system capabilities=13 sub_sm"
    new_h9 = "service hagoromo9 /bin/logwrapper /system/vendor/sony/bin/hagodaemon MediaStoreService PlayerService userAndGroup=system,system capabilities=13 nice=-5 sub_sm"
    if txt.count(old_h9) != 1:
        raise ValueError("Expected hagoromo9 line not found in init.hagoromo.rc")
    txt = txt.replace(old_h9, new_h9, 1)

    old_h10 = "service hagoromo10 /bin/logwrapper /system/vendor/sony/bin/hagodaemon OneTrackPlayerService userAndGroup=system,system sub_sm"
    new_h10 = "service hagoromo10 /bin/logwrapper /system/vendor/sony/bin/hagodaemon OneTrackPlayerService userAndGroup=system,system nice=-10 sub_sm"
    if txt.count(old_h10) != 1:
        raise ValueError("Expected hagoromo10 line not found in init.hagoromo.rc")
    txt = txt.replace(old_h10, new_h10, 1)

    return txt.encode("utf-8")


def decompress_upg_chunked(data: bytes) -> bytes:
    pos, chunks = 0, []
    while pos + 4 <= len(data):
        clen = struct.unpack("<I", data[pos : pos + 4])[0]
        if clen == 0 or pos + 4 + clen > len(data):
            break
        chunks.append(zlib.decompress(data[pos + 4 : pos + 4 + clen]))
        pos += 4 + clen
    return b"".join(chunks)


def compress_upg_chunked(raw: bytes) -> tuple[bytes, int, str, str]:
    out = bytearray()
    md5 = hashlib.md5()
    sha = hashlib.sha256()
    for off in range(0, len(raw), 4096):
        chunk = raw[off : off + 4096]
        md5.update(chunk)
        sha.update(chunk)
        comp = zlib.compress(chunk, level=9)
        out.extend(struct.pack("<I", len(comp)))
        out.extend(comp)
    out.extend(bytes(-len(out) % 4096))
    return bytes(out), len(raw), md5.hexdigest(), sha.hexdigest()


def replace_md5_entry(md5_blob: bytes, entry_name: str, new_line: str) -> bytes:
    trailing_nul = md5_blob.endswith(b"\x00")
    lines = md5_blob.rstrip(b"\x00").decode("ascii").splitlines()
    replaced = 0
    for idx, line in enumerate(lines):
        if line.strip().endswith(f" {entry_name}"):
            lines[idx] = new_line
            replaced += 1
    if replaced != 1:
        raise ValueError(f"Expected 1 md5 entry for {entry_name}, found {replaced}")
    out = ("\n".join(lines) + "\n").encode("ascii")
    if trailing_nul:
        out += b"\x00"
    return out


def rebuild_boot_image(raw_boot: bytes) -> bytes:
    if raw_boot[:8] != b"ANDROID!":
        raise ValueError("Invalid boot.img magic")
    k_sz, k_addr, r_sz, r_addr, s_sz, s_addr, tags, page_sz = struct.unpack("<8I", raw_boot[8:40])
    align = lambda n: ((n + page_sz - 1) // page_sz) * page_sz

    kernel = raw_boot[page_sz : page_sz + k_sz]
    ramdisk_off = page_sz + align(k_sz)
    ramdisk_mtk = raw_boot[ramdisk_off : ramdisk_off + r_sz]
    mtk_hdr = bytearray(ramdisk_mtk[:512])
    if mtk_hdr[:4] != b"\x88\x16\x88\x58":
        raise ValueError("Invalid MTK ramdisk header")

    cpio_orig = gzip.decompress(ramdisk_mtk[512:])
    entries = parse_cpio_newc(cpio_orig)

    patched_init = False
    patched_hago = False
    new_entries = []
    for hdr, name, payload in entries:
        if name in (b"init.rc", b"./init.rc"):
            payload = patch_init_rc(payload)
            patched_init = True
        elif name in (b"init.hagoromo.rc", b"./init.hagoromo.rc"):
            payload = patch_init_hagoromo_rc(payload)
            patched_hago = True
        new_entries.append((hdr, name, payload))
    if not (patched_init and patched_hago):
        raise ValueError(f"Missing rc files in ramdisk: init={patched_init}, hago={patched_hago}")

    cpio_new = build_cpio_newc(new_entries)
    # Round-trip verify cpio structure
    check_entries = parse_cpio_newc(cpio_new)
    if len(check_entries) != len(new_entries):
        raise ValueError("CPIO round-trip entry count mismatch")

    gz_new = gzip.compress(cpio_new, compresslevel=9, mtime=0)
    struct.pack_into("<I", mtk_hdr, 4, len(gz_new))
    new_ramdisk = bytes(mtk_hdr) + gz_new

    hdr = bytearray(raw_boot[:page_sz])
    struct.pack_into("<I", hdr, 16, len(new_ramdisk))
    sha = hashlib.sha1()
    sha.update(kernel)
    sha.update(struct.pack("<I", len(kernel)))
    sha.update(new_ramdisk)
    sha.update(struct.pack("<I", len(new_ramdisk)))
    sha.update(struct.pack("<I", s_sz))
    hdr[576:596] = sha.digest()

    out = bytearray()
    out.extend(hdr)
    out.extend(kernel)
    out.extend(b"\x00" * (align(len(kernel)) - len(kernel)))
    out.extend(new_ramdisk)
    out.extend(b"\x00" * (align(len(new_ramdisk)) - len(new_ramdisk)))
    return bytes(out)


def build_v211_images(source_upg: Path):
    print("=== 1. Building optimized_v2_11/system.img & boot.img ===")
    if OUT_IMG_DIR.exists():
        raise FileExistsError(f"Refusing to overwrite existing directory: {OUT_IMG_DIR}")
    if SOURCE_IMAGE.stat().st_size != IMAGE_SIZE or file_digest(SOURCE_IMAGE) != SOURCE_IMAGE_SHA256:
        raise ValueError("Unexpected v2 base system.img")

    ref_controller = (REFERENCE_DIRECTORY / "libEffectCtrlDmp.so").read_bytes()
    ref_sound = (REFERENCE_DIRECTORY / "libSoundService.so").read_bytes()

    all_specs = TARGET_SPECS + (LOAD_DRV_SPEC, BUILD_PROP_SPEC)
    with SOURCE_IMAGE.open("rb") as source:
        fs = ExtFS(source)
        entries = [validate_inode_multi(fs, spec) for spec in all_specs]
        all_spans = [span for _, spans in entries for span in spans]
        validate_spans(all_spans, IMAGE_SIZE)
        originals = [inode.open().read() for inode, _ in entries]
        source_sound = fs.get("/vendor/sony/lib/libSoundService.so").open().read()

    validate_controller(originals[1], ref_controller, source_sound, ref_sound)
    patched_drv = patch_load_sony_driver(originals[4])
    patched_prop = patch_build_prop(originals[5])
    replacements = [
        patch_player_app(originals[0]),
        ref_controller,
        patch_sound_service_fw(originals[2]),
        patch_library(originals[3]),
        patched_drv,
        patched_prop,
    ]
    file_hashes = dict(EXPECTED_FINAL_HASHES)
    file_hashes["/bin/load_sony_driver"] = digest(patched_drv)
    file_hashes["/build.prop"] = digest(patched_prop)

    for (path, _, _, _, _), orig, repl in zip(all_specs, originals, replacements):
        if len(orig) != len(repl):
            raise ValueError(f"Size changed for {path}")
        actual = digest(repl)
        if actual != file_hashes[path]:
            raise ValueError(f"Hash mismatch for {path}: {actual} != {file_hashes[path]}")
        print(f"  [OK] {path}: {actual}")

    OUT_IMG_DIR.mkdir()
    sys_path = OUT_IMG_DIR / "system.img"
    with SOURCE_IMAGE.open("rb") as source, sys_path.open("xb") as target:
        shutil.copyfileobj(source, target, 1024 * 1024)
        for (_, spans), repl in zip(entries, replacements):
            write_across_spans(target, spans, repl)
        target.flush()
        os.fsync(target.fileno())

    with SOURCE_IMAGE.open("rb") as source, sys_path.open("rb") as target:
        verify_unchanged(source, target, all_spans, IMAGE_SIZE)
        target.seek(0)
        fs_out = ExtFS(target)
        for path, expected_sha in file_hashes.items():
            readback = fs_out.get(path).open().read()
            if digest(readback) != expected_sha:
                raise ValueError(f"ExtFS readback hash mismatch for {path}")

    sys_sha = file_digest(sys_path)
    print(f"  [VERIFIED] {sys_path} SHA-256={sys_sha}")

    upg_entries = read_checked_upg(source_upg)
    raw_boot = decompress_upg_chunked(upg_entries[2])
    new_boot = rebuild_boot_image(raw_boot)
    boot_path = OUT_IMG_DIR / "boot.img"
    boot_path.write_bytes(new_boot)
    boot_sha = digest(new_boot)
    print(f"  [VERIFIED] {boot_path} ({len(new_boot)} bytes) SHA-256={boot_sha}")

    manifest = {
        "version": VERSION,
        "base_image_sha256": SOURCE_IMAGE_SHA256,
        "system_image_sha256": sys_sha,
        "boot_image_sha256": boot_sha,
        "files": file_hashes,
    }
    (OUT_IMG_DIR / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    return sys_path, sys_sha, boot_path, boot_sha, file_hashes


def build_v211_windows_folder(source_upg: Path, sys_path: Path, sys_sha: str, boot_path: Path, boot_sha: str, file_hashes: dict):
    print("=== 2. Building windows_full_v2_11/ (full-partition UPG) ===")
    if OUT_WIN_DIR.exists():
        raise FileExistsError(f"Refusing to overwrite existing directory: {OUT_WIN_DIR}")

    source_xml = TEMPLATE / "Data" / "Device" / "SWUpdate.xml"
    if file_digest(source_upg) != TEMPLATE_UPG_SHA256 or file_digest(source_xml) != TEMPLATE_XML_SHA256:
        raise ValueError("Unexpected v2 updater template")

    entries = read_checked_upg(source_upg)
    if len(entries) != 10:
        raise ValueError("Unexpected UPG entry count")

    # Update boot.img (entry 2)
    boot_bytes = boot_path.read_bytes()
    entries[2], boot_len, boot_md5, actual_boot_sha = compress_upg_chunked(boot_bytes)
    if actual_boot_sha != boot_sha:
        raise ValueError("Compressed boot.img identity mismatch")
    entries[1] = replace_md5_entry(entries[1], "index_2.bin", f"{boot_len} {boot_md5} index_2.bin")

    # Update system.img (entry 6)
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
    if decompress_upg_chunked(recovered[2]) != boot_bytes:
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


def build_v211_sfx_exe():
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
        "powershell -NoProfile -WindowStyle Hidden -Command \"$p = Start-Process -FilePath (Join-Path $env:WORK 'SoftwareUpdateTool.exe') -WorkingDirectory $env:WORK -PassThru; if ($p) { $p.WaitForExit() }\"\r\n"
        "cd /d \"%TEMP%\"\r\n"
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
        f"FriendlyName=NW-A40 Custom Firmware v{VERSION} Optimized Installer\r\n"
        "AppLaunched=cmd.exe /c run.cmd\r\n"
        "PostInstallCmd=<None>\r\n"
        "AdminQuietInstCmd=\r\n"
        "UserQuietInstCmd=\r\n"
        "SourceFiles=SourceFiles\r\n"
        "[Strings]\r\n"
        "FILE0=\"run.cmd\"\r\n"
        "FILE1=\"payload.zip\"\r\n"
        "[SourceFiles]\r\n"
        f"SourceFiles0={stage_dir}\r\n"
        "[SourceFiles0]\r\n"
        "%FILE0%=\r\n"
        "%FILE1%=\r\n"
    )
    sed_file.write_text(sed_content, encoding="ascii")

    subprocess.run(["iexpress.exe", "/N", "/Q", str(sed_file)], check=True)
    if not OUT_EXE.exists() or OUT_EXE.stat().st_size < 100_000_000:
        raise RuntimeError(f"IExpress output invalid: {OUT_EXE}")

    exe_sha = file_digest(OUT_EXE)
    print(f"  [VERIFIED] {OUT_EXE} ({OUT_EXE.stat().st_size:,} bytes) SHA-256={exe_sha}")
    return exe_sha


def main():
    source_upg = TEMPLATE / "Data" / "Device" / "NW_WM_FW.UPG"
    sys_path, sys_sha, boot_path, boot_sha, file_hashes = build_v211_images(source_upg)
    upg_sha = build_v211_windows_folder(source_upg, sys_path, sys_sha, boot_path, boot_sha, file_hashes)
    exe_sha = build_v211_sfx_exe()
    print("\n=== BUILD v2.11 COMPLETE ===")
    print(f"  boot.img   SHA-256: {boot_sha}")
    print(f"  system.img SHA-256: {sys_sha}")
    print(f"  UPG        SHA-256: {upg_sha}")
    print(f"  Installer  SHA-256: {exe_sha}")


if __name__ == "__main__":
    main()
