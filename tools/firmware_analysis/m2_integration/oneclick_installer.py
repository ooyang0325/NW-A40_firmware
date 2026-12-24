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


def _self_check(require_adb: bool = False) -> int:
    required = [
        deploy.VERSION_FILE,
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
        print("  [1] 一鍵安裝 / 更新 (Install / Upgrade)  [預設]")
        print("  [2] 檢查裝置狀態 (Status)")
        print("  [3] 完整移除並還原原廠 (Uninstall / Rollback)")
        print("  [4] 僅執行 ARM 引擎相容性測試 (Test ARM)")
        print("  [0] 離開 (Exit)")
        print("====================================================")
        try:
            choice = input("請選擇操作 [1]: ").strip() or "1"
        except (EOFError, KeyboardInterrupt):
            return 0
        if choice == "0":
            return 0
        mapping = {
            "1": ["--install"],
            "2": ["--status"],
            "3": ["--uninstall"],
            "4": ["--test-arm"],
        }
        cmd = mapping.get(choice)
        if cmd is None:
            print("無效選項，請輸入 0-4。")
            continue
        if adb is None:
            print("\n[錯誤] 找不到 ADB。請先安裝 Android Platform-Tools 並加入 PATH。")
        else:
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
    if not args:
        return _interactive_menu()
    adb = _resolve_adb()
    if adb is not None and "--adb" not in args:
        args = ["--adb", str(adb), *args]
    return deploy.main(args)


if __name__ == "__main__":
    raise SystemExit(main())
