#!/usr/bin/env python3
"""Unified one-click installer entrypoint for Sony NW-A40 Custom DSP."""

from __future__ import annotations

import os
from pathlib import Path
import shutil
import subprocess
import sys
from typing import List, Optional

_FROZEN_ROOT = Path(sys._MEIPASS) if getattr(sys, "frozen", False) and hasattr(sys, "_MEIPASS") else None
if _FROZEN_ROOT is not None:
    _M2_DIR = _FROZEN_ROOT / "tools" / "firmware_analysis" / "m2_integration"
else:
    _M2_DIR = Path(__file__).resolve().parent
if str(_M2_DIR) not in sys.path:
    sys.path.insert(0, str(_M2_DIR))

import deploy_m2_adb as deploy  # noqa: E402
import nw_upg_adb  # noqa: E402


def _read_version() -> str:
    try:
        return deploy.VERSION_FILE.read_text(encoding="ascii").strip()
    except OSError:
        return "unknown"


def _resolve_adb() -> Optional[Path]:
    if deploy.DEFAULT_ADB.is_file():
        return deploy.DEFAULT_ADB
    found = shutil.which("adb")
    return Path(found) if found else None


def _has_adb_device(adb: Path) -> bool:
    proc = subprocess.run([str(adb), "devices"], capture_output=True, text=True, check=False)
    if proc.returncode != 0:
        return False
    for line in proc.stdout.splitlines()[1:]:
        parts = line.strip().split()
        if len(parts) >= 2 and parts[1] == "device":
            return True
    return False


def _wait_for_adb(adb: Path, timeout_s: int = 90) -> bool:
    import time
    print(f"等待 NW-A40 重新開機並進入 ADB 模式（最多 {timeout_s} 秒）...")
    deadline = time.time() + timeout_s
    while time.time() < deadline:
        if _has_adb_device(adb):
            print("已偵測到 NW-A40 ADB 裝置！")
            return True
        time.sleep(2)
    return False


def _is_windows_admin() -> bool:
    if os.name != "nt":
        return True
    try:
        import ctypes
        return bool(ctypes.windll.shell32.IsUserAnAdmin())
    except Exception:
        return False


def _adb_script_path(action: str) -> Path:
    return deploy.SCRIPT_DIR.parent / f"{action}_adb_update.sh"


def _run_msc_adb_action(adb: Optional[Path], action: str) -> int:
    if action == "enable" and adb is not None and _has_adb_device(adb):
        print("已偵測到 NW-A40 ADB 裝置，ADB 已經是開啟狀態，無需再次啟用。")
        return 0
    script = _adb_script_path(action)
    if not script.is_file():
        print(f"[錯誤] 找不到腳本：{script}", file=sys.stderr)
        return 1
    if os.name != "nt":
        print("[提示] 目前僅 Windows 支援自動 SCSI 觸發；Linux/macOS 請使用 Rockbox scsitool。", file=sys.stderr)
        return 1
    drives = nw_upg_adb.find_walkman_drives_windows()
    if not drives:
        print("[錯誤] 找不到標籤為 WALKMAN 的 USB 儲存磁碟。請先將 NW-A40 接上電腦（USB 儲存模式）。", file=sys.stderr)
        return 1
    if not _is_windows_admin():
        print("[錯誤] 對 WALKMAN 發送 SCSI 更新指令需要系統管理員權限。", file=sys.stderr)
        print("       請對 NW-A40-Installer.bat 按右鍵 →「以系統管理員身分執行」。", file=sys.stderr)
        return 1
    letter = drives[0][0]
    label = "啟用 ADB" if action == "enable" else "關閉並還原原廠 ADB 屬性"
    print(f"偵測到 WALKMAN ({letter}:\\)，正在寫入 NW_WM_FW.UPG 並觸發重開機以{label}...")
    if not nw_upg_adb.trigger_adb_upg_windows(script, letter):
        print("[錯誤] SCSI 觸發失敗（請確認已以系統管理員身分執行且無其他程式佔用 WALKMAN 磁碟）。", file=sys.stderr)
        return 1
    print("已送出更新指令！Walkman 將自動重開機並執行設定...")
    if action == "enable" and adb is not None:
        import time
        time.sleep(5)
        if not _wait_for_adb(adb, 90):
            print("[錯誤] 等待 ADB 逾時。請確認裝置已完成開機並重新插拔 USB。", file=sys.stderr)
            return 1
    return 0


def _self_check(require_adb: bool = False) -> int:
    required = [
        deploy.VERSION_FILE,
        deploy.SCRIPT_DIR / "nw_upg_adb.py",
        _adb_script_path("enable"),
        _adb_script_path("restore"),
        deploy.SCRIPT_DIR / "hagodaemon_dsp_wrapper.sh",
        deploy.SCRIPT_DIR / "custom_dsp_sysopt.sh",
        deploy.SCRIPT_DIR / "custom_dsp.ini",
        deploy.CUSTOM_DSP_DIR / "libCustomDsp.so",
        deploy.CUSTOM_DSP_DIR / "libCustomDspHook.so",
        deploy.CUSTOM_DSP_DIR / "tests" / "test_custom_dsp_arm",
        deploy.OGG_OPUS_VFS_DIR / "libOggOpusVfs.so",
        deploy.LOGWRAPPER,
        *(deploy.SCRIPT_DIR / "ui" / name for name in deploy.UI_FILES),
    ]
    missing = [str(p) for p in required if not p.is_file() or p.stat().st_size == 0]
    adb = _resolve_adb()
    if require_adb and adb is None:
        missing.append("adb")
    if missing:
        print("Self-check FAILED; missing bundled files:", file=sys.stderr)
        for item in missing:
            print(f"  - {item}", file=sys.stderr)
        return 1
    if adb is not None and require_adb:
        proc = subprocess.run([str(adb), "version"], capture_output=True, text=True, check=False)
        if proc.returncode != 0:
            print(f"Self-check FAILED; adb version exited {proc.returncode}", file=sys.stderr)
            return 1
    print(f"Self-check OK (version {_read_version()}, adb={adb or 'system PATH'})")
    return 0


def _offer_reboot(adb: Optional[Path]) -> None:
    if adb is None:
        return
    try:
        ans = input("\n是否立即重新開機 NW-A40 以套用變更? [Y/n]: ").strip().lower()
    except EOFError:
        return
    if ans in ("", "y", "yes"):
        print("正在重新開機 NW-A40...")
        subprocess.run([str(adb), "reboot"], check=False)


def _interactive_menu() -> int:
    version = _read_version()
    adb = _resolve_adb()
    while True:
        print("\n====================================================")
        print(f"  Sony NW-A40 Custom DSP v{version} 一鍵安裝工具")
        print("====================================================")
        print(f"  ADB: {adb if adb else '未偵測到 (請安裝 Android Platform-Tools)'}")
        print("----------------------------------------------------")
        print("  [1] 一鍵安裝 / 更新 (Install / Upgrade，無 ADB 時自動啟用) [預設]")
        print("  [2] 檢查裝置狀態 (Status)")
        print("  [3] 完整移除並還原原廠 (Uninstall / Rollback)")
        print("  [4] 僅執行 ARM 引擎相容性測試 (Test ARM)")
        print("  [5] 僅透過 USB 啟用 ADB 模式 (Enable ADB via USB MSC)")
        print("  [6] 關閉 ADB 並還原原廠屬性 (Disable/Restore ADB)")
        print("  [0] 離開 (Exit)")
        print("====================================================")
        try:
            choice = input("請選擇操作 [1]: ").strip() or "1"
        except (EOFError, KeyboardInterrupt):
            return 0
        if choice == "0":
            return 0
        if choice == "5":
            _run_msc_adb_action(adb, "enable")
        elif choice == "6":
            _run_msc_adb_action(adb, "restore")
        else:
            mapping = {
                "1": ["--install"],
                "2": ["--status"],
                "3": ["--uninstall"],
                "4": ["--test-arm"],
            }
            cmd = mapping.get(choice)
            if cmd is None:
                print("無效選項，請輸入 0-6。")
                continue
            if adb is None:
                print("\n[錯誤] 找不到 ADB。請先安裝 Android Platform-Tools 並加入 PATH。")
            else:
                if choice == "1" and not _has_adb_device(adb):
                    drives = nw_upg_adb.find_walkman_drives_windows()
                    if drives:
                        letter = drives[0][0]
                        try:
                            ans = input(
                                f"\n未偵測到 ADB 裝置，但偵測到 WALKMAN ({letter}:\\)。"
                                "是否自動透過 USB 啟用 ADB 並繼續安裝? [Y/n]: "
                            ).strip().lower()
                        except EOFError:
                            ans = "n"
                        if ans in ("", "y", "yes"):
                            if _run_msc_adb_action(adb, "enable") != 0:
                                try:
                                    input("\n按 Enter 鍵返回主選單...")
                                except (EOFError, KeyboardInterrupt):
                                    return 0
                                continue
                print("\n請確認 NW-A40 已透過 USB 連接並開啟 ADB 模式...\n")
                rc = deploy.main(["--adb", str(adb), *cmd])
                if rc == 0 and choice in ("1", "3"):
                    _offer_reboot(adb)
        try:
            input("\n按 Enter 鍵返回主選單...")
        except (EOFError, KeyboardInterrupt):
            return 0


def main(argv: Optional[List[str]] = None) -> int:
    args = list(sys.argv[1:] if argv is None else argv)
    if args == ["--version"]:
        print(_read_version())
        return 0
    if args in (["--self-check"], ["--self-check", "--require-adb"]):
        return _self_check(require_adb=("--require-adb" in args or (os.name == "nt" and _FROZEN_ROOT is not None)))
    if args == ["--enable-adb"]:
        return _run_msc_adb_action(_resolve_adb(), "enable")
    if args == ["--restore-adb"]:
        return _run_msc_adb_action(_resolve_adb(), "restore")
    if not args:
        return _interactive_menu()
    adb = _resolve_adb()
    if adb is not None and "--adb" not in args:
        args = ["--adb", str(adb), *args]
    return deploy.main(args)


if __name__ == "__main__":
    raise SystemExit(main())
