#!/usr/bin/env python3
"""Milestone 2 (v2.30) ADB deployment & verification tool for Sony NW-A40."""

from __future__ import annotations

import argparse
import hashlib
import os
import subprocess
import sys
from tempfile import TemporaryDirectory
from pathlib import Path
from typing import Callable, Iterable, List, Optional, Sequence

from patch_m2_dsp_ui import patch_player

SCRIPT_DIR = Path(__file__).resolve().parent
REPO_ROOT = SCRIPT_DIR.parents[2]
DEFAULT_ADB = REPO_ROOT / "tools" / "platform-tools" / "adb.exe"
CUSTOM_DSP_DIR = REPO_ROOT / "tools" / "custom_dsp"

DEVICE_HAGODAEMON = "/system/vendor/sony/bin/hagodaemon"
DEVICE_HAGODAEMON_REAL = "/system/vendor/sony/bin/hagodaemon.real"
DEVICE_PLAYER = "/system/vendor/sony/bin/HgrmMediaPlayerApp"
DEVICE_PLAYER_REAL = f"{DEVICE_PLAYER}.real"
DEVICE_UI_DIR = "/system/vendor/sony/custom_dsp_ui"
DEVICE_PRESETS = "/tmp/custom_dsp_presets.txt"
UI_FILES = ("CustomDspPanel.qml", "CustomDspQuickToggle.qml", "CustomDspSettingsEntry.qml",
            "DspButton.qml", "DspConfig.qml")
DEVICE_LIB_DIR = "/system/vendor/sony/lib"
DEVICE_CORE_SO = f"{DEVICE_LIB_DIR}/libCustomDsp.so"
DEVICE_HOOK_SO = f"{DEVICE_LIB_DIR}/libCustomDspHook.so"
DEVICE_STATE_DIR = "/data/custom_dsp"
DEVICE_BOOTCOUNT = f"{DEVICE_STATE_DIR}/bootcount"
DEVICE_DISABLED = f"{DEVICE_STATE_DIR}/disabled"
DEVICE_DATA_INI = f"{DEVICE_STATE_DIR}/custom_dsp.ini"
DEVICE_CONTENTS_DIR = "/contents/WALKMAN/DSP"
DEVICE_CONTENTS_INI = f"{DEVICE_CONTENTS_DIR}/custom_dsp.ini"
DEVICE_KILL_CONTENTS = "/contents/custom_dsp_off"


class AdbError(RuntimeError):
    """Raised when an ADB command fails."""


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
        proc = self.run(["shell", script], check=check)
        return (proc.stdout or "").strip()

    def push(self, local: Path, remote: str) -> None:
        self.run(["push", str(local), remote], check=True)

    def pull(self, remote: str, local: Path) -> None:
        self.run(["pull", remote, str(local)], check=True)

    def remount_system(self, rw: bool) -> None:
        mode = "rw" if rw else "ro"
        self.shell(f"mount -o remount,{mode} /system")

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


def cmd_test_arm(adb: AdbClient) -> int:
    core_so = CUSTOM_DSP_DIR / "libCustomDsp.so"
    hook_so = CUSTOM_DSP_DIR / "libCustomDspHook.so"
    test_bin = CUSTOM_DSP_DIR / "tests" / "test_custom_dsp_arm"
    _require_files([core_so, hook_so, test_bin])

    remote_core = "/tmp/libCustomDsp.so"
    remote_hook = "/tmp/libCustomDspHook.so"
    remote_bin = "/tmp/test_custom_dsp_arm"

    print("[test-arm] Pushing ARMv7-hf binaries to /tmp...")
    try:
        adb.push(core_so, remote_core)
        adb.push(hook_so, remote_hook)
        adb.push(test_bin, remote_bin)
        adb.shell(f"mkdir -p /tmp/tests && chmod 0755 '{remote_bin}'")
        print("[test-arm] Running test_custom_dsp_arm on device...")
        proc = adb.run(
            ["shell", f"cd /tmp && LD_LIBRARY_PATH=/tmp {remote_bin}"],
            check=False,
        )
        if proc.stdout:
            print(proc.stdout.rstrip())
        if proc.stderr:
            print(proc.stderr.rstrip(), file=sys.stderr)
        if proc.returncode != 0 or "FAIL" in (proc.stdout or "") or "PASS" not in (proc.stdout or ""):
            rc = proc.returncode if proc.returncode != 0 else 1
            print(f"[test-arm] FAILED (exit {rc})")
            return rc
        print("[test-arm] PASSED")
        return 0
    finally:
        print("[test-arm] Cleaning up /tmp...")
        adb.shell(
            f"busybox rm -rf /tmp/tests '{remote_bin}' '{remote_hook}' '{remote_core}'",
            check=False,
        )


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
    patched = patch_player(data)
    if data == patched:
        raise AdbError(f"{source} is already patched; a clean player backup is required.")
    return expected, patched


def cmd_install(adb: AdbClient, *, force_config: bool = False) -> int:
    with TemporaryDirectory(prefix=".m2-player-", dir=SCRIPT_DIR) as scratch:
        directory = Path(scratch)
        original_hash, patched = _read_original_player(adb, directory)
        player = directory / "patched-player"
        player.write_bytes(patched)
        return _install(adb, player, original_hash, force_config)


def _install(adb: AdbClient, player: Path, original_hash: str, force_config: bool) -> int:
    core_so = CUSTOM_DSP_DIR / "libCustomDsp.so"
    hook_so = CUSTOM_DSP_DIR / "libCustomDspHook.so"
    wrapper = SCRIPT_DIR / "hagodaemon_dsp_wrapper.sh"
    ini_file = SCRIPT_DIR / "custom_dsp.ini"
    ui = {f"{DEVICE_UI_DIR}/{name}": SCRIPT_DIR / "ui" / name for name in UI_FILES}
    _require_files([core_so, hook_so, wrapper, ini_file, *ui.values()])

    expected = {
        DEVICE_CORE_SO: sha256_file(core_so),
        DEVICE_HOOK_SO: sha256_file(hook_so),
        DEVICE_HAGODAEMON: sha256_file(wrapper),
        DEVICE_PLAYER: sha256_file(player),
        **{remote: sha256_file(local) for remote, local in ui.items()},
    }
    staged_player = f"{DEVICE_PLAYER}.custom-dsp-new"

    print("[install] Remounting /system rw...")
    adb.remount_system(rw=True)
    try:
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

        print("[install] Pushing DSP libraries and hagodaemon wrapper...")
        adb.push(core_so, DEVICE_CORE_SO)
        adb.push(hook_so, DEVICE_HOOK_SO)
        adb.push(wrapper, DEVICE_HAGODAEMON)
        adb.shell(
            f"chmod 0755 '{DEVICE_CORE_SO}' '{DEVICE_HOOK_SO}' '{DEVICE_HAGODAEMON}' && "
            f"chown 0:0 '{DEVICE_CORE_SO}' '{DEVICE_HOOK_SO}' '{DEVICE_HAGODAEMON}'"
        )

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
            f"printf '0\\n' > '{DEVICE_BOOTCOUNT}' && busybox rm -f '{DEVICE_DISABLED}'"
        )

        print("[install] Installing native DSP controls...")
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

        print("[install] Verifying SHA-256 and permissions...")
        for remote, local_hash in expected.items():
            remote_hash = adb.remote_sha256(remote)
            if remote_hash != local_hash:
                raise AdbError(
                    f"SHA-256 mismatch for {remote}: expected {local_hash}, got {remote_hash}"
                )
            print(f"  OK {remote} ({local_hash[:12]}...)")

        print("[install] Installation complete. Reboot to activate Custom DSP and its player UI.")
        return 0
    finally:
        adb.shell(f"busybox rm -f '{staged_player}'", check=False)
        print("[install] Remounting /system ro...")
        adb.remount_system(rw=False)


def cmd_uninstall(adb: AdbClient) -> int:
    print("[uninstall] Remounting /system rw...")
    adb.remount_system(rw=True)
    try:
        player_backup = adb.remote_sha256(DEVICE_PLAYER_REAL)
        if player_backup:
            print("[uninstall] Restoring the original HgrmMediaPlayerApp...")
            adb.shell(f"busybox mv '{DEVICE_PLAYER_REAL}' '{DEVICE_PLAYER}'")
            if adb.remote_sha256(DEVICE_PLAYER) != player_backup:
                raise AdbError("Could not verify restored player.")
        adb.shell(f"busybox rm -rf '{DEVICE_UI_DIR}' && busybox rm -f '{DEVICE_PRESETS}'",
                  check=False)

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

        print("[uninstall] Removing installed DSP libraries and bootcount state...")
        adb.shell(
            f"busybox rm -f '{DEVICE_CORE_SO}' '{DEVICE_HOOK_SO}' "
            f"'{DEVICE_BOOTCOUNT}' '{DEVICE_DISABLED}'",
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
        f"echo \"kill_contents=$([ -e '{DEVICE_KILL_CONTENTS}' ] && echo yes || echo no)\"; "
        f"echo \"kill_data=$([ -e '{DEVICE_DISABLED}' ] && echo yes || echo no)\"; "
        f"echo \"bootcount=$(cat '{DEVICE_BOOTCOUNT}' 2>/dev/null || echo none)\"; "
        f"echo \"cfg_contents=$([ -f '{DEVICE_CONTENTS_INI}' ] && echo yes || echo no)\"; "
        f"echo \"cfg_data=$([ -f '{DEVICE_DATA_INI}' ] && echo yes || echo no)\"; "
        "pid=$(busybox pidof SoundServiceFw 2>/dev/null || "
        "for p in /proc/[0-9]*; do if [ \"$(cat $p/comm 2>/dev/null)\" = SoundServiceFw ]; then echo ${p#/proc/}; break; fi; done); "
        "echo \"pid=$pid\"; "
        "if [ -n \"$pid\" ] && [ -r \"/proc/$pid/maps\" ]; then "
        "grep -E 'libCustomDsp(Hook)?\\.so' \"/proc/$pid/maps\" 2>/dev/null || true; "
        "fi"
    )
    out = adb.shell(probe, check=False)
    info = {}
    map_lines = []
    for line in out.splitlines():
        if "=" in line and not line.startswith("/"):
            k, v = line.split("=", 1)
            info[k.strip()] = v.strip()
        elif "libCustomDsp" in line:
            map_lines.append(line)

    maps_status = parse_soundservice_maps("\n".join(map_lines))
    ui_files = sum(adb.remote_sha256(f"{DEVICE_UI_DIR}/{name}") ==
                   sha256_file(SCRIPT_DIR / "ui" / name) for name in UI_FILES)
    player_backup = adb.remote_sha256(DEVICE_PLAYER_REAL)
    player_hash = adb.remote_sha256(DEVICE_PLAYER)
    player_status = "not installed" if player_hash else "not found"
    if player_backup and player_hash != player_backup:
        try:
            with TemporaryDirectory(prefix=".m2-player-", dir=SCRIPT_DIR) as scratch:
                _, patched = _read_original_player(adb, Path(scratch), require_backup=True)
            player_status = ("patched" if hashlib.sha256(patched).hexdigest() == player_hash
                             else "modified (not verified as Custom DSP)")
        except (AdbError, OSError, ValueError):
            player_status = "unknown (could not verify)"
    print("=== NW-A40 Milestone 2 Custom DSP Status ===")
    print(f"  hagodaemon.real backup : {info.get('backup', 'unknown')}")
    print(f"  hagodaemon header      : {info.get('wrapper', 'unknown')}")
    print(f"  libCustomDsp.so        : {info.get('core', 'unknown')}")
    print(f"  libCustomDspHook.so    : {info.get('hook', 'unknown')}")
    print(f"  kill-switch (/contents): {info.get('kill_contents', 'unknown')}")
    print(f"  kill-switch (/data)    : {info.get('kill_data', 'unknown')}")
    print(f"  bootcount              : {info.get('bootcount', 'unknown')}")
    print(f"  config (/contents)     : {info.get('cfg_contents', 'unknown')}")
    print(f"  config (/data)         : {info.get('cfg_data', 'unknown')}")
    print(f"  player UI patch        : {player_status}")
    print(f"  player backup          : {'present' if player_backup else 'not found'}")
    print(f"  DSP QML assets         : {ui_files}/{len(UI_FILES)} verified")
    pid = info.get("pid", "")
    print(f"  SoundServiceFw PID     : {pid or 'not running'}")
    print(f"  maps: libCustomDspHook : {'LOADED' if maps_status['hook_loaded'] else 'not loaded'}")
    print(f"  maps: libCustomDsp     : {'LOADED' if maps_status['core_loaded'] else 'not loaded'}")
    return 0


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Deploy and manage Milestone 2 Custom DSP on Sony NW-A40 via ADB."
    )
    parser.add_argument("--adb", type=Path, default=DEFAULT_ADB, help="Path to adb executable")
    parser.add_argument("-s", "--serial", default=None, help="Target ADB device serial")

    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--install", action="store_true", help="Install DSP libraries and wrapper")
    group.add_argument("--uninstall", action="store_true", help="Uninstall DSP and restore hagodaemon")
    group.add_argument("--rollback", action="store_true", help="Alias for --uninstall")
    group.add_argument("--status", action="store_true", help="Inspect device installation and /proc/<pid>/maps")
    group.add_argument("--test-arm", action="store_true", help="Run test_custom_dsp_arm on device in /tmp")
    parser.add_argument("--force-config", action="store_true", help="With --install, replace existing DSP configs")
    return parser


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    if args.force_config and not args.install:
        parser.error("--force-config requires --install")
    adb = AdbClient(adb_path=args.adb, serial=args.serial)

    try:
        if args.test_arm:
            return cmd_test_arm(adb)
        if args.install:
            return cmd_install(adb, force_config=args.force_config)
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
