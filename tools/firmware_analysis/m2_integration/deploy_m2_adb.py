#!/usr/bin/env python3
"""Milestone 2 ADB deployment & verification tool for Sony NW-A40."""

from __future__ import annotations

import argparse
import hashlib
import re
import shutil
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
from pathlib import Path
from typing import Callable, Iterable, List, Optional, Sequence
from uuid import uuid4

from patch_m2_dsp_ui import patch_player

_FROZEN_ROOT = Path(sys._MEIPASS) if getattr(sys, "frozen", False) and hasattr(sys, "_MEIPASS") else None
if _FROZEN_ROOT is not None:
    REPO_ROOT = _FROZEN_ROOT
    SCRIPT_DIR = REPO_ROOT / "tools" / "firmware_analysis" / "m2_integration"
else:
    SCRIPT_DIR = Path(__file__).resolve().parent
    REPO_ROOT = SCRIPT_DIR.parents[2]
V221_DIR = SCRIPT_DIR.parent / "m1_v221_ui_bt"
if str(V221_DIR) not in sys.path:
    sys.path.insert(0, str(V221_DIR))
import patch_v221_bt_ui as v221_bt  # noqa: E402

DEFAULT_ADB = REPO_ROOT / "tools" / "platform-tools" / "adb.exe"
CUSTOM_DSP_DIR = REPO_ROOT / "tools" / "custom_dsp"
OGG_OPUS_VFS_DIR = REPO_ROOT / "tools" / "ogg_opus_vfs"
LOGWRAPPER = REPO_ROOT / "tools" / "logwrapper" / "logwrapper"
VERSION_FILE = SCRIPT_DIR / "VERSION"
VERSION_FORMAT = r"[0-9]\.[0-9]{2}"
DEVICE_VERSION = "/system/build.prop"
DEVICE_VERSION_REAL = f"{DEVICE_VERSION}.real"

DEVICE_HAGODAEMON = "/system/vendor/sony/bin/hagodaemon"
DEVICE_HAGODAEMON_REAL = "/system/vendor/sony/bin/hagodaemon.real"
DEVICE_SYSOPT = "/system/vendor/sony/bin/custom_dsp_sysopt.sh"
DEVICE_UAC2_KPATCH = "/system/vendor/sony/bin/uac2_kpatch"
DEVICE_SYSOPT_DONE = "/tmp/.custom_dsp_sysopt_done"
DEVICE_EXFAT_CONF = "/system/etc/exfatfuse.conf"
DEVICE_EXFAT_CONF_REAL = f"{DEVICE_EXFAT_CONF}.real"
DEVICE_PLAYER = "/system/vendor/sony/bin/HgrmMediaPlayerApp"
DEVICE_PLAYER_REAL = f"{DEVICE_PLAYER}.real"
DEVICE_UI_DIR = "/system/vendor/sony/custom_dsp_ui"
DEVICE_PRESETS = "/tmp/custom_dsp_presets.txt"
UI_FILES = ("CustomDspPanel.qml", "CustomDspQuickToggle.qml", "CustomDspSettingsEntry.qml",
            "DspButton.qml", "DspConfig.qml")
DEVICE_LIB_DIR = "/system/vendor/sony/lib"
DEVICE_CORE_SO = f"{DEVICE_LIB_DIR}/libCustomDsp.so"
DEVICE_HOOK_SO = f"{DEVICE_LIB_DIR}/libCustomDspHook.so"
DEVICE_VFS_SO = f"{DEVICE_LIB_DIR}/libOggOpusVfs.so"
DEVICE_TX_SO = f"{DEVICE_LIB_DIR}/libBtTransmitterService.so"
DEVICE_TX_SO_REAL = f"{DEVICE_TX_SO}.real"
DEVICE_MW_SO = f"{DEVICE_LIB_DIR}/libBtMw.so"
DEVICE_MW_SO_REAL = f"{DEVICE_MW_SO}.real"
DEVICE_SOUND_SERVICE_SO = f"{DEVICE_LIB_DIR}/libSoundService.so"
DEVICE_SOUND_SERVICE_SO_REAL = f"{DEVICE_SOUND_SERVICE_SO}.real"
DEVICE_USB_DAC_SO = f"{DEVICE_LIB_DIR}/libUsbDeviceAudioPlayerService.so"
DEVICE_USB_DAC_SO_REAL = f"{DEVICE_USB_DAC_SO}.real"
# Verified A50-port libUsbDeviceAudioPlayerService.so low-latency & fast rate-switch offsets:
# - 0x33874 (u32): RingBuffer prefill threshold 500/100 ms -> 20 ms
# - 0x179c0 (f64): ReadThread pause ceiling divisor 100.0 (1.05x) -> 2.0 (3.5x = 70 ms)
# - 0x1885c / 0x18866 (Thumb-2 movw/movt r8): WriteThread sleep_for 10 ms -> 1 ms
# - 0x17eb8 (u32): OpenInhal wait_avail_ms 100 ms -> 4 ms (eliminates 96 ms switch/start stall)
# - 0x17ebc (u32): OpenInhal f_start_ms 100 ms -> 10 ms (faster UAC2 async feedback lock)
# - 0x1ca5e (Thumb movs r4, #imm8): Inhal::Read PCM snd_pcm_wait timeout 100 ms -> 10 ms
USB_DAC_PREFILL_OFF = 0x33874
USB_DAC_PREFILL_TARGET_MS = 20
USB_DAC_CEILING_DIV_OFF = 0x179C0
USB_DAC_CEILING_DIV_ORIG = struct.pack("<d", 100.0)
USB_DAC_CEILING_DIV_NEW = struct.pack("<d", 2.0)
USB_DAC_WRITE_SLEEP_PATCHES = (
    (0x1885C, bytes.fromhex("49f28068"), bytes.fromhex("44f24028")),
    (0x18866, bytes.fromhex("c0f29808"), bytes.fromhex("c0f20f08")),
)
USB_DAC_WAIT_AVAIL_OFF = 0x17EB8
USB_DAC_WAIT_AVAIL_ORIG = 100
USB_DAC_WAIT_AVAIL_NEW = 4
USB_DAC_F_START_OFF = 0x17EBC
USB_DAC_F_START_ORIG = 100
USB_DAC_F_START_NEW = 10
USB_DAC_PCM_WAIT_OFF = 0x1CA5E
USB_DAC_PCM_WAIT_ORIG = bytes.fromhex("6424")
USB_DAC_PCM_WAIT_NEW = bytes.fromhex("0a24")
# Verified 7-byte WM1-identical SoundService::CreateTrack() 384/352.8 kHz unlock.
SOUND_SERVICE_384K_PATCHES = (
    (0x01745E, 0x4E, 0x4D),
    (0x017461, 0x64, 0x44),
    (0x017468, 0x02, 0x05),
    (0x01753C, 0x4B, 0x46),
    (0x01753E, 0x10, 0x20),
    (0x01753F, 0x14, 0x24),
    (0x017542, 0x02, 0x05),
)
DEVICE_TRANSLATIONS_DIR = "/system/vendor/sony/translations"
DEVICE_TRANSLATIONS_BACKUP = f"{DEVICE_TRANSLATIONS_DIR}/.m2_backup"
DEVICE_STATE_DIR = "/data/custom_dsp"
DEVICE_BOOTCOUNT = f"{DEVICE_STATE_DIR}/bootcount"
DEVICE_DISABLED = f"{DEVICE_STATE_DIR}/disabled"
DEVICE_BOOTCOUNT_MEDIAPLAYER = f"{DEVICE_STATE_DIR}/bootcount_mediaplayer"
DEVICE_DISABLED_MEDIAPLAYER = f"{DEVICE_STATE_DIR}/disabled_mediaplayer"
DEVICE_DATA_INI = f"{DEVICE_STATE_DIR}/custom_dsp.ini"
DEVICE_CONTENTS_DIR = "/contents/WALKMAN/DSP"
DEVICE_CONTENTS_INI = f"{DEVICE_CONTENTS_DIR}/custom_dsp.ini"
DEVICE_KILL_CONTENTS = "/contents/custom_dsp_off"


class AdbError(RuntimeError):
    """Raised when an ADB command fails."""


class RemountBusyError(AdbError):
    """Raised when a synced /system cannot be remounted read-only yet."""


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


class AdbClient:
    def __init__(
        self,
        adb_path: Path = DEFAULT_ADB,
        serial: Optional[str] = None,
        runner: Callable[..., subprocess.CompletedProcess] = subprocess.run,
    ) -> None:
        self.adb_path = Path(adb_path)
        self.serial = serial
        self.runner = runner

    def _base_cmd(self) -> List[str]:
        cmd = [str(self.adb_path)]
        if self.serial:
            cmd.extend(["-s", self.serial])
        return cmd

    def run(self, args: Sequence[str], check: bool = True) -> subprocess.CompletedProcess:
        cmd = self._base_cmd() + list(args)
        proc = self.runner(cmd, capture_output=True, text=True, check=False)
        if check and proc.returncode != 0:
            detail = (proc.stderr or proc.stdout or "").strip()
            raise AdbError(f"Command failed ({proc.returncode}): {' '.join(cmd)}\n{detail}")
        return proc

    def shell(self, script: str, check: bool = True) -> str:
        if not check:
            return (self.run(["shell", script], check=False).stdout or "").strip()
        # Older Sony adbd does not propagate the remote shell's exit status.
        marker = "__NW_A40_SHELL_EXIT__="
        proc = self.run(["shell", f"( {script} ); printf '\\n{marker}%s\\n' \"$?\""])
        output, sep, status = (proc.stdout or "").strip().rpartition(marker)
        if not sep or status != "0":
            raise AdbError(f"Device shell failed ({status if sep else 'no exit status'}): "
                           f"{script}\n{output.strip()}\n{(proc.stderr or '').strip()}")
        return output.strip()

    def push(self, local: Path, remote: str) -> None:
        self.run(["push", str(local), remote], check=True)

    def pull(self, remote: str, local: Path) -> None:
        self.run(["pull", remote, str(local)], check=True)

    def remount_system(self, rw: bool) -> None:
        mode = "rw" if rw else "ro"
        if not rw:
            self.shell("sync")
        try:
            self.shell(f"mount -o remount,{mode} /system")
        except AdbError as exc:
            if not rw and "device or resource busy" in str(exc).lower():
                raise RemountBusyError(str(exc)) from exc
            raise

    def remote_sha256(self, remote: str) -> Optional[str]:
        out = self.shell(
            f"if [ -f '{remote}' ]; then busybox sha256sum '{remote}' 2>/dev/null || "
            f"sha256sum '{remote}' 2>/dev/null; fi",
            check=False,
        )
        if not out:
            return None
        token = out.split()[0].strip().lower()
        return token if len(token) == 64 else None


def _require_files(paths: Iterable[Path]) -> None:
    missing = [str(p) for p in paths if not p.is_file()]
    if missing:
        raise FileNotFoundError("Missing required local artifact(s):\n  " + "\n  ".join(missing))


def _logwrapper_path(adb: AdbClient) -> str:
    path = adb.shell("busybox readlink -f /bin/logwrapper", check=False)
    if path and path not in ("/bin/logwrapper", "/system/bin/logwrapper"):
        raise AdbError(f"Unexpected /bin/logwrapper target: {path!r}")
    return path


def _deploy_logwrapper(adb: AdbClient, local: Optional[Path] = None) -> None:
    """Install a tested candidate, or restore stock when local is None."""
    path = _logwrapper_path(adb)
    if not path:
        if local is not None:
            raise AdbError("Cannot resolve /bin/logwrapper on the device")
        return
    backup = f"{path}.real"
    current = adb.remote_sha256(path)
    stock = adb.remote_sha256(backup)
    if local is None:
        if not stock:
            adb.shell(f"[ ! -e '{backup}' ] && [ ! -L '{backup}' ]")
            return
        if stock == current:
            return
    if local is not None and not current:
        raise AdbError(f"Cannot verify existing {path}; leaving it untouched")

    work = f"/tmp/nw-a40-logwrapper-{uuid4().hex}"
    staged = f"{path}.custom-dsp-{uuid4().hex}"
    digest = stock if local is None else sha256_file(local)
    if local is not None and digest == current:
        if not stock:
            raise AdbError(f"{path} already matches the candidate but has no stock backup")
        return
    if local is not None:
        adb.shell(f"umask 077 && mkdir '{work}'")
    try:
        source = backup
        if local is not None:
            source = f"{work}/logwrapper"
            adb.push(local, source)
            if adb.remote_sha256(source) != digest:
                raise AdbError("Staged logwrapper failed SHA-256 verification")
            adb.shell(f"chmod 0755 '{source}' && "
                      f"{{ LD_BIND_NOW=1 '{source}' /system/bin/sh -c 'exit 42'; "
                      '[ "$?" = 42 ]; }')

        # /system is managed by the caller; only remount a read-only /bin or rootfs.
        mount = adb.shell(
            "busybox awk '$2 == \"/\" || $2 == \"/bin\" || $2 == \"/system\" "
            "{print $2, $4}' /proc/mounts"
        )
        mounts = dict(parts[:2] for line in mount.splitlines() if len((parts := line.split())) >= 2)
        mountpoint = next((point for point in ("/system", "/bin", "/")
                           if point in mounts and path.startswith(point.rstrip("/") + "/")), "")
        if not mountpoint:
            raise AdbError(f"Cannot determine mount for {path}")
        remount = "ro" in mounts[mountpoint].split(",")
        if remount:
            adb.shell(f"mount -o remount,rw {mountpoint}")
        try:
            if stock is None:
                # Link atomically without overwriting an existing backup.
                adb.shell(f"[ ! -L '{path}' ] && [ -f '{path}' ] && [ -x '{path}' ] && "
                          f"[ ! -e '{backup}' ] && [ ! -L '{backup}' ] && "
                          f"busybox ln '{path}' '{backup}'")
                stock = current
            adb.shell(f"[ ! -L '{backup}' ] && [ -f '{backup}' ] && [ -x '{backup}' ]")
            if adb.remote_sha256(backup) != stock:
                raise AdbError(f"Could not verify the stock backup: {backup}")
            adb.shell(f"busybox cp -p '{source}' '{staged}'")
            if local is not None:
                adb.shell(f"chown 0:0 '{staged}' && chmod 0755 '{staged}'")
            if adb.remote_sha256(staged) != digest:
                raise AdbError("Replacement logwrapper failed SHA-256 verification")
            adb.shell(f"[ ! -L '{path}' ] && {{ [ ! -e '{path}' ] || [ -f '{path}' ]; }} && "
                      f"busybox mv '{staged}' '{path}'")
            if adb.remote_sha256(path) != digest:
                raise AdbError(f"Could not verify {path} after replacement")
            action = "Installed custom" if local is not None else "Restored stock"
            print(f"{action} logwrapper at {path}.")
        finally:
            adb.shell(f"busybox rm -f '{staged}'", check=False)
            if remount:
                adb.shell(f"sync && mount -o remount,ro {mountpoint}")
    finally:
        if local is not None:
            adb.shell(f"busybox rm -rf '{work}'", check=False)


def _logwrapper_status(adb: AdbClient) -> str:
    try:
        path = _logwrapper_path(adb)
    except AdbError:
        return "unexpected device path"
    current = adb.remote_sha256(path) if path else None
    if not current:
        return "not found"
    stock = adb.remote_sha256(f"{path}.real")
    state = "custom (stock backup present)" if stock and stock != current else "stock"
    rss = adb.shell(
        'for pid in $(busybox pidof logwrapper 2>/dev/null); do '
        'busybox grep "^VmRSS:" "/proc/$pid/status" 2>/dev/null; done | '
        "busybox awk '{n++; sum += $2} END {if (n) print sum \" KiB across \" n \" processes\"}'",
        check=False,
    )
    return f"{state}; RSS {rss}" if rss else state


def cmd_test_arm(adb: AdbClient) -> int:
    core_so = CUSTOM_DSP_DIR / "libCustomDsp.so"
    hook_so = CUSTOM_DSP_DIR / "libCustomDspHook.so"
    test_bin = CUSTOM_DSP_DIR / "tests" / "test_custom_dsp_arm"
    _require_files([core_so, hook_so, test_bin])

    work = f"/tmp/nw-a40-dsp-{uuid4().hex}"
    remote_core = f"{work}/libCustomDsp.so"
    remote_hook = f"{work}/libCustomDspHook.so"
    remote_bin = f"{work}/test_custom_dsp_arm"

    print("[test-arm] Pushing ARMv7-hf binaries to /tmp...")
    adb.shell(f"umask 077 && mkdir '{work}'")
    try:
        adb.push(core_so, remote_core)
        adb.push(hook_so, remote_hook)
        adb.push(test_bin, remote_bin)
        adb.shell(f"mkdir '{work}/tests' && chmod 0755 '{remote_bin}'")
        print("[test-arm] Running test_custom_dsp_arm on device...")
        try:
            out = adb.shell(f"cd '{work}' && LD_BIND_NOW=1 LD_LIBRARY_PATH='{work}' "
                            f"LD_PRELOAD='{remote_hook}' './test_custom_dsp_arm' 2>&1")
        except AdbError as exc:
            print(f"[test-arm] FAILED: {exc}", file=sys.stderr)
            return 1
        print(out)
        if "custom DSP tests: PASS" not in [line.strip() for line in out.splitlines()]:
            print("[test-arm] FAILED: missing successful test result")
            return 1
        print("[test-arm] PASSED")
        return 0
    finally:
        print("[test-arm] Cleaning up /tmp...")
        adb.shell(f"busybox rm -rf '{work}'")


def _free_kib(report: str, mount: str) -> int:
    # BusyBox may wrap a long filesystem name onto its own line.
    for line in report.splitlines()[1:]:
        fields = line.split()
        if len(fields) >= 5 and fields[-1] == mount and fields[-2].endswith("%"):
            if fields[-3].isascii() and fields[-3].isdigit():
                return int(fields[-3])
    raise AdbError(f"Could not determine free space for {mount}: {report!r}")


def preflight(adb: AdbClient) -> None:
    arch = adb.shell("busybox uname -m")
    if "armv7" not in arch:
        raise AdbError(f"Pre-flight: expected ARMv7, got {arch!r}")
    kernel = adb.shell("busybox uname -r")
    if not kernel.startswith("3.10."):
        raise AdbError(f"Pre-flight: expected Linux 3.10.x, got {kernel!r}")
    for path in (DEVICE_HAGODAEMON, DEVICE_PLAYER):
        if adb.shell(f"if [ -f '{path}' ]; then echo yes; fi") != "yes":
            raise AdbError(f"Pre-flight: required Sony binary missing: {path}")
    for mount, minimum in (("/system", 4096), ("/data", 2048)):
        available = _free_kib(adb.shell(f"busybox df -k {mount}"), mount)
        if available < minimum:
            raise AdbError(f"Pre-flight: {mount} has {available} KiB free; need {minimum} KiB")
    if cmd_test_arm(adb) != 0:
        raise AdbError("Pre-flight: LD_BIND_NOW=1 ARM test failed")


def _parse_version(data: bytes) -> str:
    lines = data.splitlines()
    props = [[line[len(key):] for line in lines if line.startswith(key)]
             for key in (b"ro.sony.version=", b"ro.sony.swid=")]
    versions, swids = props
    if (not versions or len(set(versions)) != 1
            or not re.fullmatch(VERSION_FORMAT.encode(), versions[0])
            or not swids or set(swids) != {b"03.01.E." + versions[0] + b".00"}):
        raise AdbError(f"Unexpected or inconsistent Sony version properties in {DEVICE_VERSION}")
    return versions[0].decode("ascii")


def _version_bytes(data: bytes, version: str) -> bytes:
    old = _parse_version(data).encode("ascii")
    new = version.encode("ascii")
    for left, right in ((b"ro.sony.version=", b""), (b"ro.sony.swid=03.01.E.", b".00")):
        pattern = rb"(?m)^" + re.escape(left + old + right) + rb"(?=\r?$)"
        data = re.sub(pattern, left + new + right, data)
    if _parse_version(data) != version:
        raise AdbError("Could not prepare Sony version properties")
    return data


def _version_metadata(adb: AdbClient, path: str) -> str:
    result = adb.shell(f"[ ! -L '{path}' ] && [ -f '{path}' ] && "
                       f"busybox stat -c '%a %u %g' '{path}'")
    if not re.fullmatch(r"[0-7]{3,4} [0-9]+ [0-9]+", result):
        raise AdbError(f"Could not read permissions and ownership of {path}")
    return result


def _version_backup_present(adb: AdbClient) -> bool:
    status = adb.shell(f"if [ -L '{DEVICE_VERSION_REAL}' ] || [ -e '{DEVICE_VERSION_REAL}' ]; "
                       "then echo present; else echo missing; fi")
    if status not in {"present", "missing"}:
        raise AdbError("Could not determine version backup state")
    return status == "present"


def _record_original_version(adb: AdbClient, expected: str, metadata: str) -> None:
    backup = DEVICE_VERSION_REAL
    if not _version_backup_present(adb):
        staged = f"{backup}.{uuid4().hex}"
        try:
            adb.shell(f"busybox cp -p '{DEVICE_VERSION}' '{staged}'")
            if (adb.remote_sha256(staged) != expected
                    or _version_metadata(adb, staged) != metadata):
                raise AdbError("Version backup staging failed verification")
            # A hard link publishes the verified copy without replacing an existing backup.
            adb.shell(f"[ ! -e '{backup}' ] && [ ! -L '{backup}' ] && "
                      f"busybox ln '{staged}' '{backup}'")
        finally:
            adb.shell(f"busybox rm -f '{staged}'", check=False)
        if adb.remote_sha256(backup) != expected:
            raise AdbError("Original version backup failed verification")
    if not adb.remote_sha256(backup):
        raise AdbError("Version backup is not readable")
    _version_metadata(adb, backup)


def _replace_version(adb: AdbClient, source: str, digest: str, metadata: str,
                     local: Optional[Path] = None) -> None:
    work = f"{DEVICE_VERSION}.custom-dsp-{uuid4().hex}"
    staged = f"{work}/build.prop"
    upload = f"{work}/build.prop.payload"
    adb.shell(f"umask 077 && mkdir '{work}'")
    try:
        adb.shell(f"busybox cp -p '{source}' '{staged}'")
        if local is not None:
            adb.push(local, upload)
            adb.shell(f"cat '{upload}' > '{staged}'")
        if adb.remote_sha256(staged) != digest or _version_metadata(adb, staged) != metadata:
            raise AdbError("Staged build.prop failed verification; current version untouched")
        adb.shell(f"[ ! -L '{DEVICE_VERSION}' ] && "
                  f"{{ [ ! -e '{DEVICE_VERSION}' ] || [ -f '{DEVICE_VERSION}' ]; }} && "
                  f"busybox mv '{staged}' '{DEVICE_VERSION}'")
        if (adb.remote_sha256(DEVICE_VERSION) != digest
                or _version_metadata(adb, DEVICE_VERSION) != metadata):
            raise AdbError("Updated build.prop failed readback verification; run --rollback")
    finally:
        adb.shell(f"busybox rm -rf '{work}'", check=False)


def _install_config(adb: AdbClient, template: Path, remote: str, force: bool) -> None:
    if adb.shell(f"if [ -L '{remote}' ]; then echo link; fi") == "link":
        raise AdbError(f"Refusing to overwrite symlink: {remote}")
    if not force:
        status = adb.shell(
            f"if [ -e '{remote}' ]; then echo exists; else echo missing; fi"
        )
        if status == "exists":
            print(f"[install] Preserving {remote}")
            return
        if status != "missing":
            raise AdbError(f"Could not check whether {remote} exists: {status!r}")
    adb.push(template, remote)


def patch_player_all(data: bytes) -> bytes:
    patched = patch_player(data)
    patched, _ = v221_bt.info_patch(patched)
    return patched


def _read_original_player(adb: AdbClient, scratch: Path, *, require_backup: bool = False):
    source = DEVICE_PLAYER_REAL
    expected = adb.remote_sha256(source)
    if not expected and not require_backup:
        source = DEVICE_PLAYER
        expected = adb.remote_sha256(source)
    if not expected:
        raise AdbError(f"Could not identify player binary: {source}")
    original = scratch / "original-player"
    adb.pull(source, original)
    if sha256_file(original) != expected:
        raise AdbError(f"Player changed during pull: {source}")
    data = original.read_bytes()
    patched = patch_player_all(data)
    if data == patched:
        raise AdbError(f"{source} is already patched; a clean player backup is required.")
    return expected, patched


def _prepare_v221_bt_patches(adb: AdbClient, scratch: Path):
    """Pull and prepare v2.21 LDAC HQ (.so) and 13-locale (.qm) patches."""
    so_patches = []
    for lib_name, remote_lib, remote_backup in (
        (v221_bt.TX, DEVICE_TX_SO, DEVICE_TX_SO_REAL),
        (v221_bt.MW, DEVICE_MW_SO, DEVICE_MW_SO_REAL),
    ):
        backup_hash = adb.remote_sha256(remote_backup)
        source = remote_backup if backup_hash else remote_lib
        src_hash = backup_hash or adb.remote_sha256(remote_lib)
        if not src_hash:
            raise AdbError(f"Missing required Bluetooth library: {remote_lib}")
        local_src = scratch / lib_name
        adb.pull(source, local_src)
        if sha256_file(local_src) != src_hash:
            raise AdbError(f"Bluetooth library changed during pull: {source}")
        data = local_src.read_bytes()
        v221_bt.check(data, lib_name)
        changes = v221_bt.ldac_changes(data, lib_name)
        if changes:
            patched_data = v221_bt.patch(data, lib_name, changes)
            local_patched = scratch / f"{lib_name}.patched"
            local_patched.write_bytes(patched_data)
            so_patches.append((
                remote_lib, remote_backup, src_hash, local_patched,
                hashlib.sha256(patched_data).hexdigest(), "0755",
            ))

    qm_patches = []
    for locale in v221_bt.QM_HASHES:
        name = f"HgrmMediaPlayerApp_{locale}.qm"
        remote = f"{DEVICE_TRANSLATIONS_DIR}/{name}"
        backup = f"{DEVICE_TRANSLATIONS_BACKUP}/{name}"
        backup_hash = adb.remote_sha256(backup)
        source = backup if backup_hash else remote
        src_hash = backup_hash or adb.remote_sha256(remote)
        if not src_hash:
            continue
        local_src = scratch / name
        adb.pull(source, local_src)
        if sha256_file(local_src) != src_hash:
            raise AdbError(f"Translation file changed during pull: {source}")
        data = local_src.read_bytes()
        v221_bt.check(data, name)
        patched_data, _ = v221_bt.label_patch(data, name)
        local_patched = scratch / f"{name}.patched"
        local_patched.write_bytes(patched_data)
        qm_patches.append((
            remote, backup, src_hash, local_patched,
            hashlib.sha256(patched_data).hexdigest(), "0644",
        ))
    return so_patches, qm_patches


def patch_usb_dac_low_latency(data: bytes) -> bytes:
    """Tune libUsbDeviceAudioPlayerService.so for A/V lip-sync and fast rate switching.

    - Lowers RingBuffer prefill to 20 ms, widens ReadThread pause ceiling
      (1.05x -> 3.5x = 70 ms), and cuts WriteThread poll sleep (10 -> 1 ms).
    - Cuts OpenInhal initial wait_avail_ms (100 -> 4 ms), UAC2 f_start (100 -> 10 ms),
      and PCM snd_pcm_wait timeout (100 -> 10 ms) so rapid host sample-rate switches
      (e.g. macOS CoreAudio) tear down and rebind without racing or timing out.
    """
    if len(data) < USB_DAC_PREFILL_OFF + 4:
        return data
    prefill = struct.unpack_from("<I", data, USB_DAC_PREFILL_OFF)[0]
    ceiling = data[USB_DAC_CEILING_DIV_OFF:USB_DAC_CEILING_DIV_OFF + 8]
    wait_avail = struct.unpack_from("<I", data, USB_DAC_WAIT_AVAIL_OFF)[0]
    f_start = struct.unpack_from("<I", data, USB_DAC_F_START_OFF)[0]
    pcm_wait = data[USB_DAC_PCM_WAIT_OFF:USB_DAC_PCM_WAIT_OFF + 2]
    already_patched = (
        prefill == USB_DAC_PREFILL_TARGET_MS
        and ceiling == USB_DAC_CEILING_DIV_NEW
        and wait_avail == USB_DAC_WAIT_AVAIL_NEW
        and f_start == USB_DAC_F_START_NEW
        and pcm_wait == USB_DAC_PCM_WAIT_NEW
        and all(data[off:off + len(new)] == new for off, _old, new in USB_DAC_WRITE_SLEEP_PATCHES)
    )
    if already_patched:
        return data
    if prefill not in (500, 100, USB_DAC_PREFILL_TARGET_MS):
        return data
    if ceiling not in (USB_DAC_CEILING_DIV_ORIG, USB_DAC_CEILING_DIV_NEW):
        return data
    if wait_avail not in (USB_DAC_WAIT_AVAIL_ORIG, USB_DAC_WAIT_AVAIL_NEW):
        return data
    if f_start not in (USB_DAC_F_START_ORIG, USB_DAC_F_START_NEW):
        return data
    if pcm_wait not in (USB_DAC_PCM_WAIT_ORIG, USB_DAC_PCM_WAIT_NEW):
        return data
    if not all(
        data[off:off + len(old)] in (old, new)
        for off, old, new in USB_DAC_WRITE_SLEEP_PATCHES
    ):
        return data
    buf = bytearray(data)
    struct.pack_into("<I", buf, USB_DAC_PREFILL_OFF, USB_DAC_PREFILL_TARGET_MS)
    buf[USB_DAC_CEILING_DIV_OFF:USB_DAC_CEILING_DIV_OFF + 8] = USB_DAC_CEILING_DIV_NEW
    struct.pack_into("<I", buf, USB_DAC_WAIT_AVAIL_OFF, USB_DAC_WAIT_AVAIL_NEW)
    struct.pack_into("<I", buf, USB_DAC_F_START_OFF, USB_DAC_F_START_NEW)
    buf[USB_DAC_PCM_WAIT_OFF:USB_DAC_PCM_WAIT_OFF + 2] = USB_DAC_PCM_WAIT_NEW
    for off, _old, new in USB_DAC_WRITE_SLEEP_PATCHES:
        buf[off:off + len(new)] = new
    return bytes(buf)


def _prepare_usb_dac_latency_patch(adb: AdbClient, scratch: Path):
    backup_hash = adb.remote_sha256(DEVICE_USB_DAC_SO_REAL)
    source = DEVICE_USB_DAC_SO_REAL if backup_hash else DEVICE_USB_DAC_SO
    src_hash = backup_hash or adb.remote_sha256(DEVICE_USB_DAC_SO)
    if not src_hash:
        return None
    local_src = scratch / "libUsbDeviceAudioPlayerService.so"
    adb.pull(source, local_src)
    if sha256_file(local_src) != src_hash:
        raise AdbError(f"USB DAC library changed during pull: {source}")
    data = local_src.read_bytes()
    patched = patch_usb_dac_low_latency(data)
    if patched == data:
        return None
    local_patched = scratch / "libUsbDeviceAudioPlayerService.so.patched"
    local_patched.write_bytes(patched)
    return (
        DEVICE_USB_DAC_SO, DEVICE_USB_DAC_SO_REAL, src_hash, local_patched,
        hashlib.sha256(patched).hexdigest(), "0755",
    )


def restore_sound_service_192k(data: bytes) -> bytes:
    """Revert the v2.64-v2.66 7-byte 384 kHz patch back to A50-port's 192 kHz cap.

    NW-A40/A50 CXD3778GF hardware cannot output native 352.8/384 kHz I2S PCM when
    Direct Source bypasses Sony's FilterChain (causing silent playback while VU
    meters still move). Keeping stock 176.4/192 kHz output lets libsoxr VHQ
    downconvert 352.8/384 kHz USB DAC and local streams cleanly in all modes.
    """
    if len(data) <= 0x017542:
        return data
    if not all(data[off] == new for off, _old, new in SOUND_SERVICE_384K_PATCHES):
        return data
    buf = bytearray(data)
    for off, old, _new in SOUND_SERVICE_384K_PATCHES:
        buf[off] = old
    return bytes(buf)


def _restore_sound_service_192k_on_device(adb: AdbClient, scratch: Path) -> None:
    backup_hash = adb.remote_sha256(DEVICE_SOUND_SERVICE_SO_REAL)
    if backup_hash:
        print(f"[install] Restoring stock 192 kHz {DEVICE_SOUND_SERVICE_SO} from backup...")
        adb.shell(
            f"busybox mv '{DEVICE_SOUND_SERVICE_SO_REAL}' '{DEVICE_SOUND_SERVICE_SO}' && "
            f"chown 0:0 '{DEVICE_SOUND_SERVICE_SO}' && chmod 0755 '{DEVICE_SOUND_SERVICE_SO}'"
        )
        if adb.remote_sha256(DEVICE_SOUND_SERVICE_SO) != backup_hash:
            raise AdbError(f"Could not verify restored {DEVICE_SOUND_SERVICE_SO}")
        return
    src_hash = adb.remote_sha256(DEVICE_SOUND_SERVICE_SO)
    if not src_hash:
        return
    local_src = scratch / "libSoundService.so"
    adb.pull(DEVICE_SOUND_SERVICE_SO, local_src)
    if sha256_file(local_src) != src_hash:
        raise AdbError(f"libSoundService.so changed during pull: {DEVICE_SOUND_SERVICE_SO}")
    data = local_src.read_bytes()
    restored = restore_sound_service_192k(data)
    if restored == data:
        return
    print(f"[install] Reverting legacy 384 kHz patch on {DEVICE_SOUND_SERVICE_SO}...")
    local_restored = scratch / "libSoundService.so.restored"
    local_restored.write_bytes(restored)
    restored_hash = hashlib.sha256(restored).hexdigest()
    staged = f"{DEVICE_SOUND_SERVICE_SO}.custom-dsp-restore"
    adb.push(local_restored, staged)
    try:
        if adb.remote_sha256(staged) != restored_hash:
            raise AdbError("Staged libSoundService.so failed SHA-256 verification")
        adb.shell(
            f"chown 0:0 '{staged}' && chmod 0755 '{staged}' && "
            f"busybox mv '{staged}' '{DEVICE_SOUND_SERVICE_SO}'"
        )
    finally:
        adb.shell(f"busybox rm -f '{staged}'", check=False)
    if adb.remote_sha256(DEVICE_SOUND_SERVICE_SO) != restored_hash:
        raise AdbError(f"Could not verify restored {DEVICE_SOUND_SERVICE_SO}")


def cmd_install(adb: AdbClient, *, force_config: bool = False,
                skip_preflight: bool = False, version: Optional[str] = None,
                logwrapper: Optional[Path] = None) -> int:
    version = VERSION_FILE.read_text(encoding="ascii").strip() if version is None else version
    if not re.fullmatch(VERSION_FORMAT, version):
        raise ValueError("Version must use Sony's N.NN format (for example 2.31)")
    if logwrapper is not None:
        _require_files([logwrapper])
    elif LOGWRAPPER.is_file():
        logwrapper = LOGWRAPPER
    else:
        print(f"[install] Optional ARMv7 logwrapper not found at {LOGWRAPPER}; skipping.")
    if skip_preflight:
        print("[install] WARNING: skipping the device and ARM runtime pre-flight checks.")
    else:
        preflight(adb)
    with TemporaryDirectory(prefix=".m2-player-", dir=SCRIPT_DIR) as scratch:
        directory = Path(scratch)
        if adb.shell("busybox readlink /build.prop") != DEVICE_VERSION:
            raise AdbError(f"Unexpected /build.prop source; expected a link to {DEVICE_VERSION}")
        metadata = _version_metadata(adb, DEVICE_VERSION)
        build_prop = directory / "build.prop"
        adb.pull(DEVICE_VERSION, build_prop)
        original_version_hash = sha256_file(build_prop)
        if adb.remote_sha256(DEVICE_VERSION) != original_version_hash:
            raise AdbError("Device build.prop changed during pull")
        build_prop.write_bytes(_version_bytes(build_prop.read_bytes(), version))
        original_hash, patched = _read_original_player(adb, directory)
        player = directory / "patched-player"
        player.write_bytes(patched)
        so_patches, qm_patches = _prepare_v221_bt_patches(adb, directory)
        usb_patch = _prepare_usb_dac_latency_patch(adb, directory)
        if usb_patch is not None:
            so_patches.append(usb_patch)
        return _install(adb, player, original_hash, force_config, build_prop, version,
                        original_version_hash, metadata, so_patches, qm_patches, logwrapper)


def strip_exfat_single_thread(text: str) -> str:
    lines = []
    for line in text.splitlines(keepends=True):
        stripped = line.rstrip("\r\n")
        eol = line[len(stripped):]
        if stripped.lstrip().startswith("#"):
            lines.append(line)
            continue
        updated = re.sub(r"(?:^|[ \t]+)-s(?=[ \t]|$)", "", stripped).strip()
        lines.append(updated + eol)
    return "".join(lines)


def _prepare_exfatfuse_patch(adb: AdbClient, scratch: Path):
    for candidate in (DEVICE_EXFAT_CONF, "/etc/exfatfuse.conf"):
        src_hash = adb.remote_sha256(candidate)
        if src_hash:
            local_src = scratch / "exfatfuse.conf"
            adb.pull(candidate, local_src)
            if sha256_file(local_src) != src_hash:
                raise AdbError(f"exfatfuse.conf changed during pull: {candidate}")
            raw = local_src.read_bytes()
            text = raw.decode("utf-8", errors="surrogateescape")
            updated_text = strip_exfat_single_thread(text)
            if updated_text == text:
                return None
            patched_bytes = updated_text.encode("utf-8", errors="surrogateescape")
            local_patched = scratch / "exfatfuse.conf.patched"
            local_patched.write_bytes(patched_bytes)
            backup = f"{candidate}.real"
            return (candidate, backup, src_hash, local_patched,
                    hashlib.sha256(patched_bytes).hexdigest())
    return None


def _install(adb: AdbClient, player: Path, original_hash: str, force_config: bool,
             build_prop: Path, version: str, original_version_hash: str, metadata: str,
             so_patches: Sequence = (), qm_patches: Sequence = (),
             logwrapper: Optional[Path] = None) -> int:
    core_so = CUSTOM_DSP_DIR / "libCustomDsp.so"
    hook_so = CUSTOM_DSP_DIR / "libCustomDspHook.so"
    uac2_kpatch = CUSTOM_DSP_DIR / "uac2_kpatch"
    vfs_so = OGG_OPUS_VFS_DIR / "libOggOpusVfs.so"
    wrapper = SCRIPT_DIR / "hagodaemon_dsp_wrapper.sh"
    sysopt = SCRIPT_DIR / "custom_dsp_sysopt.sh"
    ini_file = SCRIPT_DIR / "custom_dsp.ini"
    ui = {f"{DEVICE_UI_DIR}/{name}": SCRIPT_DIR / "ui" / name for name in UI_FILES}
    _require_files([core_so, hook_so, wrapper, sysopt, ini_file, *ui.values()])

    expected = {
        DEVICE_CORE_SO: sha256_file(core_so),
        DEVICE_HOOK_SO: sha256_file(hook_so),
        DEVICE_HAGODAEMON: sha256_file(wrapper),
        DEVICE_SYSOPT: sha256_file(sysopt),
        DEVICE_PLAYER: sha256_file(player),
        **{remote: sha256_file(local) for remote, local in ui.items()},
    }
    if vfs_so.is_file():
        expected[DEVICE_VFS_SO] = sha256_file(vfs_so)
    else:
        print(f"[install] Optional ARMv7 libOggOpusVfs.so not found at {vfs_so}; skipping.")
    if uac2_kpatch.is_file():
        expected[DEVICE_UAC2_KPATCH] = sha256_file(uac2_kpatch)
    else:
        print(f"[install] Optional ARMv7 uac2_kpatch not found at {uac2_kpatch}; skipping.")
    staged_player = f"{DEVICE_PLAYER}.custom-dsp-new"
    staged_files = [staged_player]

    print("[install] Remounting /system rw...")
    adb.remount_system(rw=True)
    verified = False
    try:
        if logwrapper is not None:
            _deploy_logwrapper(adb, logwrapper)
        if (adb.remote_sha256(DEVICE_VERSION) != original_version_hash
                or _version_metadata(adb, DEVICE_VERSION) != metadata):
            raise AdbError("Device build.prop changed before backup")
        _record_original_version(adb, original_version_hash, metadata)
        if adb.remote_sha256(DEVICE_PLAYER_REAL) is None:
            if adb.remote_sha256(DEVICE_PLAYER) != original_hash:
                raise AdbError("Player changed before backup; retry with a stable firmware image.")
            adb.shell(
                f"if [ ! -e '{DEVICE_PLAYER_REAL}' ]; then "
                f"busybox cp -p '{DEVICE_PLAYER}' '{DEVICE_PLAYER_REAL}'; fi"
            )
        if adb.remote_sha256(DEVICE_PLAYER_REAL) != original_hash:
            raise AdbError("Could not verify original player backup.")

        # Never overwrite an existing hagodaemon.real backup
        adb.shell(
            f"if [ ! -e '{DEVICE_HAGODAEMON_REAL}' ]; then "
            f"cp -a '{DEVICE_HAGODAEMON}' '{DEVICE_HAGODAEMON_REAL}' || "
            f"mv '{DEVICE_HAGODAEMON}' '{DEVICE_HAGODAEMON_REAL}'; "
            f"chmod 0755 '{DEVICE_HAGODAEMON_REAL}'; fi"
        )

        print("[install] Pushing DSP libraries, hagodaemon wrapper, and sysopt script...")
        adb.push(core_so, DEVICE_CORE_SO)
        adb.push(hook_so, DEVICE_HOOK_SO)
        adb.push(wrapper, DEVICE_HAGODAEMON)
        adb.push(sysopt, DEVICE_SYSOPT)
        adb.shell(
            f"chmod 0755 '{DEVICE_CORE_SO}' '{DEVICE_HOOK_SO}' '{DEVICE_HAGODAEMON}' '{DEVICE_SYSOPT}' && "
            f"chown 0:0 '{DEVICE_CORE_SO}' '{DEVICE_HOOK_SO}' '{DEVICE_HAGODAEMON}' '{DEVICE_SYSOPT}'"
        )
        if vfs_so.is_file():
            adb.push(vfs_so, DEVICE_VFS_SO)
            adb.shell(f"chmod 0755 '{DEVICE_VFS_SO}' && chown 0:0 '{DEVICE_VFS_SO}'")
        if uac2_kpatch.is_file():
            adb.push(uac2_kpatch, DEVICE_UAC2_KPATCH)
            adb.shell(f"chmod 0755 '{DEVICE_UAC2_KPATCH}' && chown 0:0 '{DEVICE_UAC2_KPATCH}'")

        print("[install] Checking DSP configs and resetting bootcount...")
        # UID/GID 100 belongs to both Sony processes. Keep the directory
        # root-owned and non-writable so they cannot replace boot-guard files.
        adb.shell(f"mkdir -p '{DEVICE_STATE_DIR}' && chown 0:100 '{DEVICE_STATE_DIR}' "
                  f"&& chmod 0750 '{DEVICE_STATE_DIR}'")
        _install_config(adb, ini_file, DEVICE_DATA_INI, force_config)
        adb.shell(f"chown 0:100 '{DEVICE_DATA_INI}' && chmod 0660 '{DEVICE_DATA_INI}'")
        has_contents = adb.shell("if [ -d /contents ]; then echo yes; fi")
        if has_contents == "yes":
            adb.shell(f"mkdir -p '{DEVICE_CONTENTS_DIR}'")
            _install_config(adb, ini_file, DEVICE_CONTENTS_INI, force_config)
            # FAT-backed /contents can reject chmod; its mount grants access instead.
            adb.shell(f"chmod 0666 '{DEVICE_CONTENTS_INI}'", check=False)

        adb.shell(
            f"printf '0\\n' > '{DEVICE_BOOTCOUNT}' && "
            f"printf '0\\n' > '{DEVICE_BOOTCOUNT_MEDIAPLAYER}' && "
            f"busybox rm -f '{DEVICE_DISABLED}' '{DEVICE_DISABLED_MEDIAPLAYER}'"
        )

        print("[install] Installing native DSP controls and BT Info UI...")
        adb.shell(f"mkdir -p '{DEVICE_UI_DIR}' && chmod 0755 '{DEVICE_UI_DIR}'")
        for remote, local in ui.items():
            adb.push(local, remote)
            adb.shell(f"chown 0:0 '{remote}' && chmod 0644 '{remote}'")
            if adb.remote_sha256(remote) != expected[remote]:
                raise AdbError(f"QML upload verification failed: {remote}")
        adb.push(player, staged_player)
        if adb.remote_sha256(staged_player) != expected[DEVICE_PLAYER]:
            raise AdbError("Staged player failed SHA-256 verification; current player untouched.")
        adb.shell(f"chown 0:0 '{staged_player}' && chmod 0755 '{staged_player}' && "
                  f"busybox mv '{staged_player}' '{DEVICE_PLAYER}'")

        if so_patches or qm_patches:
            print("[install] Installing v2.21 LDAC HQ (990 kbps) & 13-locale translations...")
            if qm_patches:
                adb.shell(f"mkdir -p '{DEVICE_TRANSLATIONS_BACKUP}' && "
                          f"chown 0:0 '{DEVICE_TRANSLATIONS_BACKUP}' && "
                          f"chmod 0755 '{DEVICE_TRANSLATIONS_BACKUP}'")
            for remote, backup, src_hash, local_patched, patched_hash, mode in (*so_patches, *qm_patches):
                if adb.remote_sha256(backup) is None:
                    if adb.remote_sha256(remote) != src_hash:
                        raise AdbError(f"{remote} changed before backup.")
                    adb.shell(
                        f"if [ ! -e '{backup}' ]; then "
                        f"busybox cp -p '{remote}' '{backup}'; fi"
                    )
                if adb.remote_sha256(backup) != src_hash:
                    raise AdbError(f"Could not verify backup: {backup}")
                staged = f"{remote}.custom-dsp-new"
                staged_files.append(staged)
                adb.push(local_patched, staged)
                if adb.remote_sha256(staged) != patched_hash:
                    raise AdbError(f"Staged file failed SHA-256 verification: {remote}")
                adb.shell(f"chown 0:0 '{staged}' && chmod {mode} '{staged}' && "
                          f"busybox mv '{staged}' '{remote}'")
                expected[remote] = patched_hash

        _restore_sound_service_192k_on_device(adb, player.parent)

        with TemporaryDirectory(prefix=".m2-exfat-", dir=SCRIPT_DIR) as exfat_scratch:
            exfat_patch = _prepare_exfatfuse_patch(adb, Path(exfat_scratch))
            if exfat_patch is not None:
                ex_remote, ex_backup, ex_src_hash, ex_local_patched, ex_patched_hash = exfat_patch
                print(f"[install] Enabling multi-threaded exFAT ({ex_remote})...")
                if adb.remote_sha256(ex_backup) is None:
                    if adb.remote_sha256(ex_remote) != ex_src_hash:
                        raise AdbError(f"{ex_remote} changed before backup.")
                    adb.shell(
                        f"if [ ! -e '{ex_backup}' ]; then "
                        f"busybox cp -p '{ex_remote}' '{ex_backup}'; fi"
                    )
                staged_exfat = f"{ex_remote}.custom-dsp-new"
                staged_files.append(staged_exfat)
                adb.push(ex_local_patched, staged_exfat)
                if adb.remote_sha256(staged_exfat) != ex_patched_hash:
                    raise AdbError(f"Staged file failed SHA-256 verification: {ex_remote}")
                adb.shell(f"chown 0:0 '{staged_exfat}' && chmod 0644 '{staged_exfat}' && "
                          f"busybox mv '{staged_exfat}' '{ex_remote}'")
                expected[ex_remote] = ex_patched_hash

        print("[install] Verifying SHA-256 and permissions...")
        for remote, local_hash in expected.items():
            remote_hash = adb.remote_sha256(remote)
            if remote_hash != local_hash:
                raise AdbError(
                    f"SHA-256 mismatch for {remote}: expected {local_hash}, got {remote_hash}"
                )
            print(f"  OK {remote} ({local_hash[:12]}...)")

        updated_hash = sha256_file(build_prop)
        if updated_hash != original_version_hash:
            _replace_version(adb, DEVICE_VERSION, updated_hash, metadata, build_prop)
        verified = True
    finally:
        for staged in staged_files:
            adb.shell(f"busybox rm -f '{staged}'", check=False)
        print("[install] Remounting /system ro...")
        try:
            adb.remount_system(rw=False)
        except RemountBusyError:
            if verified:
                print("[install] Note: /system busy until reboot (synced); reboot to remount ro cleanly")
            else:
                print("[install] Warning: /system is still writable after the failed install.",
                      file=sys.stderr)
    print(f"[install] Installation complete (firmware {version}). Reboot to activate changes.")
    return 0


def cmd_uninstall(adb: AdbClient) -> int:
    print("[uninstall] Remounting /system rw...")
    adb.remount_system(rw=True)
    try:
        _deploy_logwrapper(adb)
        if _version_backup_present(adb):
            metadata = _version_metadata(adb, DEVICE_VERSION_REAL)
            digest = adb.remote_sha256(DEVICE_VERSION_REAL)
            if not digest:
                raise AdbError("Could not read original build.prop backup")
            if (adb.remote_sha256(DEVICE_VERSION) != digest
                    or _version_metadata(adb, DEVICE_VERSION) != metadata):
                _replace_version(adb, DEVICE_VERSION_REAL, digest, metadata)
            print("[uninstall] Original firmware version properties restored.")
        player_backup = adb.remote_sha256(DEVICE_PLAYER_REAL)
        if player_backup:
            print("[uninstall] Restoring the original HgrmMediaPlayerApp...")
            adb.shell(f"busybox mv '{DEVICE_PLAYER_REAL}' '{DEVICE_PLAYER}'")
            if adb.remote_sha256(DEVICE_PLAYER) != player_backup:
                raise AdbError("Could not verify restored player.")
        adb.shell(f"busybox rm -rf '{DEVICE_UI_DIR}' && busybox rm -f '{DEVICE_PRESETS}'",
                  check=False)

        for remote_lib, remote_backup in (
            (DEVICE_TX_SO, DEVICE_TX_SO_REAL),
            (DEVICE_MW_SO, DEVICE_MW_SO_REAL),
            (DEVICE_SOUND_SERVICE_SO, DEVICE_SOUND_SERVICE_SO_REAL),
            (DEVICE_USB_DAC_SO, DEVICE_USB_DAC_SO_REAL),
        ):
            lib_backup = adb.remote_sha256(remote_backup)
            if lib_backup:
                print(f"[uninstall] Restoring {remote_backup} -> {remote_lib}...")
                adb.shell(
                    f"busybox mv '{remote_backup}' '{remote_lib}' && "
                    f"chmod 0755 '{remote_lib}' && chown 0:0 '{remote_lib}'"
                )
                if adb.remote_sha256(remote_lib) != lib_backup:
                    raise AdbError(f"Could not verify restored {remote_lib}.")

        has_qm_backup = adb.shell(
            f"if [ -d '{DEVICE_TRANSLATIONS_BACKUP}' ]; then echo yes; fi", check=False
        )
        if has_qm_backup == "yes":
            print("[uninstall] Restoring original translation (.qm) files...")
            for locale in v221_bt.QM_HASHES:
                name = f"HgrmMediaPlayerApp_{locale}.qm"
                backup = f"{DEVICE_TRANSLATIONS_BACKUP}/{name}"
                remote = f"{DEVICE_TRANSLATIONS_DIR}/{name}"
                qm_backup = adb.remote_sha256(backup)
                if qm_backup:
                    adb.shell(
                        f"busybox mv '{backup}' '{remote}' && "
                        f"chmod 0644 '{remote}' && chown 0:0 '{remote}'"
                    )
                    if adb.remote_sha256(remote) != qm_backup:
                        raise AdbError(f"Could not verify restored {remote}.")
            adb.shell(f"busybox rmdir '{DEVICE_TRANSLATIONS_BACKUP}' 2>/dev/null || true", check=False)

        has_backup = adb.shell(
            f"if [ -e '{DEVICE_HAGODAEMON_REAL}' ]; then echo yes; fi", check=False
        )
        if has_backup == "yes":
            print("[uninstall] Restoring hagodaemon.real -> hagodaemon...")
            adb.shell(
                f"busybox mv '{DEVICE_HAGODAEMON_REAL}' '{DEVICE_HAGODAEMON}' && "
                f"chmod 0755 '{DEVICE_HAGODAEMON}' && chown 0:0 '{DEVICE_HAGODAEMON}'"
            )
        else:
            print("[uninstall] Warning: hagodaemon.real not found; leaving hagodaemon untouched.")

        exfat_backup = adb.remote_sha256(DEVICE_EXFAT_CONF_REAL)
        if exfat_backup:
            print(f"[uninstall] Restoring {DEVICE_EXFAT_CONF_REAL} -> {DEVICE_EXFAT_CONF}...")
            adb.shell(
                f"busybox mv '{DEVICE_EXFAT_CONF_REAL}' '{DEVICE_EXFAT_CONF}' && "
                f"chmod 0644 '{DEVICE_EXFAT_CONF}' && chown 0:0 '{DEVICE_EXFAT_CONF}'"
            )
            if adb.remote_sha256(DEVICE_EXFAT_CONF) != exfat_backup:
                raise AdbError(f"Could not verify restored {DEVICE_EXFAT_CONF}.")

        print("[uninstall] Removing installed DSP libraries, sysopt script, and bootcount state...")
        adb.shell(
            f"busybox rm -f '{DEVICE_CORE_SO}' '{DEVICE_HOOK_SO}' '{DEVICE_VFS_SO}' '{DEVICE_SYSOPT}' '{DEVICE_UAC2_KPATCH}' "
            f"'{DEVICE_BOOTCOUNT}' '{DEVICE_DISABLED}' "
            f"'{DEVICE_BOOTCOUNT_MEDIAPLAYER}' '{DEVICE_DISABLED_MEDIAPLAYER}' && "
            f"busybox rm -rf '{DEVICE_SYSOPT_DONE}'",
            check=False,
        )
        print("[uninstall] Rollback complete. Reboot device to restore stock SoundServiceFw.")
        return 0
    finally:
        print("[uninstall] Remounting /system ro...")
        adb.remount_system(rw=False)


def parse_soundservice_maps(maps_text: str) -> dict:
    return {
        "hook_loaded": "libCustomDspHook.so" in maps_text,
        "core_loaded": "libCustomDsp.so" in maps_text,
    }


def cmd_status(adb: AdbClient) -> int:
    probe = (
        f"echo \"backup=$([ -e '{DEVICE_HAGODAEMON_REAL}' ] && echo yes || echo no)\"; "
        f"echo \"wrapper=$(head -n 1 '{DEVICE_HAGODAEMON}' 2>/dev/null)\"; "
        f"echo \"core=$([ -f '{DEVICE_CORE_SO}' ] && echo yes || echo no)\"; "
        f"echo \"hook=$([ -f '{DEVICE_HOOK_SO}' ] && echo yes || echo no)\"; "
        f"echo \"vfs=$([ -f '{DEVICE_VFS_SO}' ] && echo yes || echo no)\"; "
        f"echo \"sysopt=$([ -x '{DEVICE_SYSOPT}' ] && echo yes || echo no)\"; "
        f"echo \"exfat_conf=$([ -f '/etc/exfatfuse.conf' ] && tr '\\n' ' ' < '/etc/exfatfuse.conf' || echo missing)\"; "
        f"echo \"exfat_backup=$([ -e '{DEVICE_EXFAT_CONF_REAL}' ] && echo yes || echo no)\"; "
        f"echo \"kill_contents=$([ -e '{DEVICE_KILL_CONTENTS}' ] && echo yes || echo no)\"; "
        f"echo \"kill_data=$([ -e '{DEVICE_DISABLED}' ] && echo yes || echo no)\"; "
        f"echo \"bootcount=$(cat '{DEVICE_BOOTCOUNT}' 2>/dev/null || echo none)\"; "
        f"echo \"cfg_contents=$([ -f '{DEVICE_CONTENTS_INI}' ] && echo yes || echo no)\"; "
        f"echo \"cfg_data=$([ -f '{DEVICE_DATA_INI}' ] && echo yes || echo no)\"; "
        "pid=$(busybox pidof SoundServiceFw 2>/dev/null || "
        "for p in /proc/[0-9]*; do if [ \"$(cat $p/comm 2>/dev/null)\" = SoundServiceFw ]; then echo ${p#/proc/}; break; fi; done); "
        "echo \"pid=$pid\"; "
        "if [ -n \"$pid\" ] && [ -r \"/proc/$pid/maps\" ]; then "
        "grep -E 'libCustomDsp(Hook)?\\.so' \"/proc/$pid/maps\" 2>/dev/null | sed 's/^/SS_MAP=/' || true; "
        "fi; "
        "bt_pid=$(busybox pidof BtTransmitterService 2>/dev/null || "
        "for p in /proc/[0-9]*; do if [ \"$(cat $p/comm 2>/dev/null)\" = BtTransmitterSe ]; then echo ${p#/proc/}; break; fi; done); "
        "echo \"bt_pid=$bt_pid\"; "
        "if [ -n \"$bt_pid\" ] && [ -r \"/proc/$bt_pid/maps\" ]; then "
        "grep -E 'libCustomDsp(Hook)?\\.so' \"/proc/$bt_pid/maps\" 2>/dev/null | sed 's/^/BT_MAP=/' || true; "
        "fi"
    )
    out = adb.shell(probe, check=False)
    info = {}
    ss_map_lines = []
    bt_map_lines = []
    for line in out.splitlines():
        if line.startswith("SS_MAP="):
            ss_map_lines.append(line[len("SS_MAP="):])
        elif line.startswith("BT_MAP="):
            bt_map_lines.append(line[len("BT_MAP="):])
        elif "=" in line and not line.startswith("/"):
            k, v = line.split("=", 1)
            info[k.strip()] = v.strip()

    maps_status = parse_soundservice_maps("\n".join(ss_map_lines))
    bt_maps_status = parse_soundservice_maps("\n".join(bt_map_lines))
    ui_files = sum(adb.remote_sha256(f"{DEVICE_UI_DIR}/{name}") ==
                   sha256_file(SCRIPT_DIR / "ui" / name) for name in UI_FILES)
    player_backup = adb.remote_sha256(DEVICE_PLAYER_REAL)
    player_hash = adb.remote_sha256(DEVICE_PLAYER)
    player_status = "not installed" if player_hash else "not found"
    bt_info_status = "unknown"
    if player_backup and player_hash == player_backup:
        player_status = "stock"
        bt_info_status = "stock"
    elif player_backup and player_hash != player_backup:
        try:
            with TemporaryDirectory(prefix=".m2-player-", dir=SCRIPT_DIR) as scratch:
                orig_path = Path(scratch) / "original-player"
                adb.pull(DEVICE_PLAYER_REAL, orig_path)
                if sha256_file(orig_path) == player_backup:
                    orig_data = orig_path.read_bytes()
                    dsp_only = patch_player(orig_data)
                    combined, _ = v221_bt.info_patch(dsp_only)
                    if hashlib.sha256(combined).hexdigest() == player_hash:
                        player_status = "patched (DSP + BT Info)"
                        bt_info_status = "patched"
                    elif hashlib.sha256(dsp_only).hexdigest() == player_hash:
                        player_status = "patched (DSP only)"
                        bt_info_status = "stock"
                    else:
                        player_status = "modified (not verified as Custom DSP)"
        except (AdbError, OSError, ValueError):
            player_status = "unknown (could not verify)"

    tx_hash = adb.remote_sha256(DEVICE_TX_SO)
    mw_hash = adb.remote_sha256(DEVICE_MW_SO)
    if tx_hash == v221_bt.TX_BASE and mw_hash == v221_bt.MW_BASE:
        ldac_status = "active (HQ 990 kbps)"
    elif tx_hash == v221_bt.V220_TX or mw_hash == v221_bt.V220_MW:
        ldac_status = "not patched (v2.20 forced 660 kbps)"
    elif tx_hash is None and mw_hash is None:
        ldac_status = "unavailable"
    else:
        ldac_status = "unknown"

    qm_patched = 0
    qm_total = len(v221_bt.QM_HASHES)
    for locale, stock_hash in v221_bt.QM_HASHES.items():
        name = f"HgrmMediaPlayerApp_{locale}.qm"
        remote_qm = adb.remote_sha256(f"{DEVICE_TRANSLATIONS_DIR}/{name}")
        backup_qm = adb.remote_sha256(f"{DEVICE_TRANSLATIONS_BACKUP}/{name}")
        if remote_qm and backup_qm == stock_hash and remote_qm != stock_hash:
            qm_patched += 1
    print("=== NW-A40 Milestone 2 Custom DSP Status ===")
    try:
        props = adb.shell(f"busybox grep -E '^ro\\.sony\\.(version|swid)=' '{DEVICE_VERSION}'")
        version = _parse_version(props.encode("ascii"))
        active = adb.shell("getprop ro.sony.version", check=False)
        active_note = f" (running: {active}; reboot to apply)" if active and active != version else ""
        print(f"  firmware version       : {version}{active_note}")
    except (AdbError, UnicodeError) as exc:
        print(f"  firmware version       : unavailable ({exc})")
    print(f"  hagodaemon.real backup : {info.get('backup', 'unknown')}")
    print(f"  hagodaemon header      : {info.get('wrapper', 'unknown')}")
    print(f"  libCustomDsp.so        : {info.get('core', 'unknown')}")
    print(f"  libCustomDspHook.so    : {info.get('hook', 'unknown')}")
    print(f"  libOggOpusVfs.so       : {info.get('vfs', 'unknown')}")
    print(f"  logwrapper            : {_logwrapper_status(adb)}")
    print(f"  custom_dsp_sysopt.sh   : {info.get('sysopt', 'unknown')}")
    exfat_raw = info.get("exfat_conf", "")
    if not exfat_raw or exfat_raw == "missing":
        exfat_status = "not found"
    elif re.search(r"(?:^|\s)-s(?:\s|$)", exfat_raw):
        exfat_status = "single-threaded (-s present)"
    else:
        exfat_status = "multi-threaded (-s removed)"
    if info.get("exfat_backup") == "yes":
        exfat_status += " [backup present]"
    print(f"  exfatfuse.conf         : {exfat_status}")
    print(f"  kill-switch (/contents): {info.get('kill_contents', 'unknown')}")
    print(f"  kill-switch (/data)    : {info.get('kill_data', 'unknown')}")
    print(f"  bootcount              : {info.get('bootcount', 'unknown')}")
    print(f"  config (/contents)     : {info.get('cfg_contents', 'unknown')}")
    print(f"  config (/data)         : {info.get('cfg_data', 'unknown')}")
    print(f"  player UI patch        : {player_status}")
    print(f"  player backup          : {'present' if player_backup else 'not found'}")
    print(f"  DSP QML assets         : {ui_files}/{len(UI_FILES)} verified")
    print(f"  v2.21 LDAC HQ          : {ldac_status}")
    print(f"  v2.21 LDAC HQ labels   : {qm_patched}/{qm_total} patched")
    print(f"  v2.21 BT Info UI       : {bt_info_status}")
    pid = info.get("pid", "")
    print(f"  SoundServiceFw PID     : {pid or 'not running'}")
    print(f"  maps: libCustomDspHook : {'LOADED' if maps_status['hook_loaded'] else 'not loaded'}")
    print(f"  maps: libCustomDsp     : {'LOADED' if maps_status['core_loaded'] else 'not loaded'}")
    bt_pid = info.get("bt_pid", "")
    print(f"  BtTransmitterService PID: {bt_pid or 'not running'}")
    print(f"  bt: libCustomDspHook   : {'LOADED' if bt_maps_status['hook_loaded'] else 'not loaded'}")
    return 0


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Deploy and manage Milestone 2 Custom DSP on Sony NW-A40 via ADB."
    )
    parser.add_argument("--adb", type=Path, help="Path to adb executable (default: local platform-tools or PATH)")
    parser.add_argument("-s", "--serial", default=None, help="Target ADB device serial")

    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--install", action="store_true", help="Install DSP libraries and wrapper")
    group.add_argument("--uninstall", action="store_true", help="Uninstall DSP and restore hagodaemon")
    group.add_argument("--rollback", action="store_true", help="Alias for --uninstall")
    group.add_argument("--status", action="store_true", help="Inspect device installation and /proc/<pid>/maps")
    group.add_argument("--test-arm", action="store_true", help="Run test_custom_dsp_arm on device in /tmp")
    parser.add_argument("--force-config", action="store_true", help="With --install, replace existing DSP configs")
    parser.add_argument("--skip-preflight", action="store_true",
                        help="With --install, explicitly bypass device and ARM runtime checks")
    parser.add_argument("--version", help="With --install, override VERSION using Sony N.NN format")
    parser.add_argument("--logwrapper", type=Path,
                        help="With --install, require this ARMv7 logwrapper instead of the default")
    return parser


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    if args.force_config and not args.install:
        parser.error("--force-config requires --install")
    if args.skip_preflight and not args.install:
        parser.error("--skip-preflight requires --install")
    if args.version is not None and not args.install:
        parser.error("--version requires --install")
    if args.logwrapper is not None and not args.install:
        parser.error("--logwrapper requires --install")
    default_adb = DEFAULT_ADB if DEFAULT_ADB.is_file() else Path(shutil.which("adb") or "adb")
    adb = AdbClient(adb_path=args.adb or default_adb, serial=args.serial)

    try:
        if args.test_arm:
            return cmd_test_arm(adb)
        if args.install:
            return cmd_install(adb, force_config=args.force_config,
                               skip_preflight=args.skip_preflight, version=args.version,
                               logwrapper=args.logwrapper)
        if args.uninstall or args.rollback:
            return cmd_uninstall(adb)
        if args.status:
            return cmd_status(adb)
    except (AdbError, OSError, ValueError) as exc:
        print(f"Error: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
