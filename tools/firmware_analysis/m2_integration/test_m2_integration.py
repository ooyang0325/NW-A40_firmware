#!/usr/bin/env python3
"""Unit and integration tests for Milestone 2 on-device integration."""

from __future__ import annotations

import os
import hashlib
import io
import json
import re
import shutil
import struct
import subprocess
import sys
import tarfile
import time
from tempfile import TemporaryDirectory
import unittest
import zipfile
import zlib
from contextlib import redirect_stdout
from pathlib import Path
from typing import List
from unittest.mock import Mock, patch

M2_DIR = Path(__file__).resolve().parent
REPO_ROOT = M2_DIR.parents[2]
CUSTOM_DSP_DIR = REPO_ROOT / "tools" / "custom_dsp"
WRAPPER_SH = M2_DIR / "hagodaemon_dsp_wrapper.sh"
SYSOPT_SH = M2_DIR / "custom_dsp_sysopt.sh"
DEFAULT_INI = M2_DIR / "custom_dsp.ini"
DEPLOY_PY = M2_DIR / "deploy_m2_adb.py"
BENCHMARK_PY = M2_DIR / "benchmark_v230_perf.py"

sys.path.insert(0, str(M2_DIR))
import benchmark_v230_perf  # noqa: E402
import deploy_m2_adb  # noqa: E402
import patch_m2_dsp_ui as ui_patcher  # noqa: E402
import release_leak_scan  # noqa: E402


def shell_reply(cmd, stdout="", remote_status=0):
    if "__NW_A40_SHELL_EXIT__=" in cmd[-1]:
        stdout += f"\n__NW_A40_SHELL_EXIT__={remote_status}\n"
    return subprocess.CompletedProcess(cmd, 0, stdout=stdout, stderr="")


def find_sh() -> str:
    for candidate in (
        r"C:\Program Files\Git\bin\sh.exe",
        shutil.which("sh"),
    ):
        if candidate and Path(candidate).is_file():
            return str(candidate)
    raise unittest.SkipTest("POSIX sh not available")


class TestWrapperScript(unittest.TestCase):
    mock_exe: Path | None = None

    @classmethod
    def setUpClass(cls) -> None:
        gcc = Path(r"C:\msys64\ucrt64\bin\gcc.exe")
        if gcc.is_file():
            src = M2_DIR / f"_mock_hago_{os.getpid()}.c"
            exe = M2_DIR / f"_mock_hago_{os.getpid()}.exe"
            src.write_text(
                "#include <stdio.h>\n"
                "#include <stdlib.h>\n"
                "#ifdef _WIN32\n"
                "#include <windows.h>\n"
                "#define SLEEP_SEC(s) Sleep((s) * 1000)\n"
                "#else\n"
                "#include <unistd.h>\n"
                "#define SLEEP_SEC(s) sleep(s)\n"
                "#endif\n"
                "int main(int argc, char **argv) {\n"
                "    const char *out = getenv(\"TEST_OUT_FILE\");\n"
                "    const char *slp = getenv(\"TEST_SLEEP_SEC\");\n"
                "    const char *lp = getenv(\"LD_PRELOAD\");\n"
                "    const char *cfg = getenv(\"CUSTOM_DSP_CONFIG\");\n"
                "    FILE *f = fopen(out, \"w\");\n"
                "    int i;\n"
                "    if (!f) return 2;\n"
                "    fprintf(f, \"ARGS=\");\n"
                "    for (i = 1; i < argc; ++i) fprintf(f, \"%s%s\", i > 1 ? \" \" : \"\", argv[i]);\n"
                "    fprintf(f, \"\\nLD_PRELOAD=%s\\nCUSTOM_DSP_CONFIG=%s\\n\", lp ? lp : \"\", cfg ? cfg : \"\");\n"
                "    fprintf(f, \"QML_READ=%s\\nQML_WRITE=%s\\n\", getenv(\"QML_XHR_ALLOW_FILE_READ\") ? getenv(\"QML_XHR_ALLOW_FILE_READ\") : \"\", getenv(\"QML_XHR_ALLOW_FILE_WRITE\") ? getenv(\"QML_XHR_ALLOW_FILE_WRITE\") : \"\");\n"
                "    fclose(f);\n"
                "    if (slp && atoi(slp) > 0) SLEEP_SEC(atoi(slp));\n"
                "    return 0;\n"
                "}\n",
                encoding="utf-8",
            )
            proc = subprocess.run([str(gcc), str(src), "-o", str(exe)], capture_output=True, text=True)
            src.unlink(missing_ok=True)
            if proc.returncode == 0 and exe.is_file():
                cls.mock_exe = exe

    @classmethod
    def tearDownClass(cls) -> None:
        if cls.mock_exe and cls.mock_exe.exists():
            cls.mock_exe.unlink(missing_ok=True)

    def setUp(self) -> None:
        self.sh = find_sh()
        self.sandbox = M2_DIR / f"_test_sandbox_{os.getpid()}"
        if self.sandbox.exists():
            shutil.rmtree(self.sandbox)
        (self.sandbox / "system" / "vendor" / "sony" / "bin").mkdir(parents=True)
        (self.sandbox / "system" / "vendor" / "sony" / "lib").mkdir(parents=True)
        (self.sandbox / "contents" / "WALKMAN" / "DSP").mkdir(parents=True)
        (self.sandbox / "data" / "custom_dsp").mkdir(parents=True)

        self.out_file = self.sandbox / "exec_env.txt"
        self.real_bin = self.sandbox / "system" / "vendor" / "sony" / "bin" / "hagodaemon.real"
        self.hook_lib = self.sandbox / "system" / "vendor" / "sony" / "lib" / "libCustomDspHook.so"
        self.hook_lib.write_bytes(b"ELF_MOCK")

        if self.mock_exe and self.mock_exe.is_file():
            shutil.copy2(self.mock_exe, self.real_bin)
        else:
            self.real_bin.write_text(
                "#!/bin/sh\n"
                "{\n"
                "  printf 'ARGS=%s\\n' \"$*\"\n"
                "  printf 'LD_PRELOAD=%s\\n' \"${LD_PRELOAD:-}\"\n"
                "  printf 'CUSTOM_DSP_CONFIG=%s\\n' \"${CUSTOM_DSP_CONFIG:-}\"\n"
                "  printf 'QML_READ=%s\\nQML_WRITE=%s\\n' \"${QML_XHR_ALLOW_FILE_READ:-}\" \"${QML_XHR_ALLOW_FILE_WRITE:-}\"\n"
                "} > \"$TEST_OUT_FILE\"\n"
                "if [ -n \"${TEST_SLEEP_SEC:-}\" ]; then sleep \"$TEST_SLEEP_SEC\"; fi\n",
                encoding="utf-8",
                newline="\n",
            )
            self.real_bin.chmod(0o755)

    def tearDown(self) -> None:
        if self.sandbox.exists():
            shutil.rmtree(self.sandbox, ignore_errors=True)

    def _run_wrapper(self, args: List[str], extra_env: dict | None = None) -> dict:
        env = os.environ.copy()
        env.pop("LD_PRELOAD", None)
        env.pop("CUSTOM_DSP_CONFIG", None)
        env.pop("QML_XHR_ALLOW_FILE_READ", None)
        env.pop("QML_XHR_ALLOW_FILE_WRITE", None)
        rel_sandbox = self.sandbox.relative_to(M2_DIR).as_posix()
        rel_out = self.out_file.relative_to(M2_DIR).as_posix()
        env["CUSTOM_DSP_ROOT"] = rel_sandbox
        env["TEST_OUT_FILE"] = rel_out
        env["CUSTOM_DSP_WATCHDOG_SEC"] = "60"
        if extra_env:
            env.update(extra_env)
        proc = subprocess.run(
            [self.sh, WRAPPER_SH.name] + args,
            cwd=str(M2_DIR),
            env=env,
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(proc.returncode, 0, f"stderr: {proc.stderr}")
        parsed = {}
        for line in self.out_file.read_text(encoding="utf-8").splitlines():
            k, v = line.split("=", 1)
            parsed[k] = v
        return parsed

    def test_lf_line_endings_and_syntax(self) -> None:
        raw = WRAPPER_SH.read_bytes()
        self.assertNotIn(b"\r\n", raw, "Wrapper script must use LF line endings")
        proc = subprocess.run([self.sh, "-n", WRAPPER_SH.as_posix()], capture_output=True, text=True)
        self.assertEqual(proc.returncode, 0, proc.stderr)

    def test_non_sound_service_not_wrapped(self) -> None:
        for argv in (
            ["appmgrservice", "sub_sm"],
            ["BtCommonService", "sub_sm"],
            ["HgrmMediaPlayerApp"],
        ):
            res = self._run_wrapper(argv)
            self.assertEqual(res["LD_PRELOAD"], "")
            self.assertEqual(res["CUSTOM_DSP_CONFIG"], "")
            self.assertEqual(res["ARGS"], " ".join(argv))
            self.assertFalse((self.sandbox / "data" / "custom_dsp" / "bootcount").exists())

    def test_bt_transmitter_service_injects_preload(self) -> None:
        data_ini = self.sandbox / "data" / "custom_dsp" / "custom_dsp.ini"
        data_ini.write_text("[DSP]\nbypass=off\n", encoding="utf-8")
        res = self._run_wrapper(["BtCommonService", "BtTransmitterService", "sub_sm"])
        self.assertTrue(res["LD_PRELOAD"].endswith("/system/vendor/sony/lib/libCustomDspHook.so"))
        self.assertTrue(res["CUSTOM_DSP_CONFIG"].endswith("/data/custom_dsp/custom_dsp.ini"))

    def test_bt_transmitter_promotes_all_mtkbt_pids_even_if_chrt_fails(self) -> None:
        busybox = self.sandbox / "busybox"
        busybox.write_text(
            "#!/bin/sh\n"
            "case \"$*\" in\n"
            "  'pidof mtkbt') echo '123 456';;\n"
            "  'chrt -f -p 45 '*) echo \"$*\" >> \"$CUSTOM_DSP_ROOT/rt.txt\"; exit 1;;\n"
            "esac\n",
            encoding="utf-8", newline="\n",
        )
        busybox.chmod(0o755)
        env = {"PATH": str(self.sandbox) + os.pathsep + os.environ["PATH"]}
        self.hook_lib.unlink()
        args = ["BtCommonService", "BtTransmitterService", "sub_sm"]
        self.assertEqual(self._run_wrapper(args, env)["ARGS"], " ".join(args))
        expected = ["chrt -f -p 45 123", "chrt -f -p 45 456"]
        result = self.sandbox / "rt.txt"
        for _ in range(100):
            if result.exists() and result.read_text().splitlines() == expected:
                break
            time.sleep(0.02)
        self.assertEqual(result.read_text().splitlines(), expected)

    def test_only_media_player_launch_path_exports_xhr_flags(self) -> None:
        for args in (["appmgrservice", "sub_sm"], ["HgrmMediaPlayerApp"]):
            res = self._run_wrapper(args)
            self.assertEqual((res["QML_READ"], res["QML_WRITE"]), ("1", "1"))
            self.assertEqual(res["LD_PRELOAD"], "")
        res = self._run_wrapper(["BtCommonService", "sub_sm"])
        self.assertEqual((res["QML_READ"], res["QML_WRITE"]), ("", ""))

    def test_sound_service_injects_preload_and_prefers_contents_ini(self) -> None:
        contents_ini = self.sandbox / "contents" / "WALKMAN" / "DSP" / "custom_dsp.ini"
        data_ini = self.sandbox / "data" / "custom_dsp" / "custom_dsp.ini"
        contents_ini.write_text("[DSP]\nbypass=off\n", encoding="utf-8")
        data_ini.write_text("[DSP]\nbypass=on\n", encoding="utf-8")

        res = self._run_wrapper(
            ["SoundServiceFw", "capabilities=23", "userAndGroup=system,system", "nice=-15", "sub_sm"]
        )
        self.assertEqual(res["LD_PRELOAD"], self.hook_lib.relative_to(M2_DIR).as_posix())
        self.assertEqual(res["CUSTOM_DSP_CONFIG"], contents_ini.relative_to(M2_DIR).as_posix())
        bootcount = (self.sandbox / "data" / "custom_dsp" / "bootcount").read_text(encoding="utf-8").strip()
        self.assertEqual(bootcount, "1")

    def test_sound_service_falls_back_to_data_ini(self) -> None:
        data_ini = self.sandbox / "data" / "custom_dsp" / "custom_dsp.ini"
        data_ini.write_text("[DSP]\nbypass=off\n", encoding="utf-8")

        res = self._run_wrapper(["SoundServiceFw", "sub_sm"])
        self.assertEqual(res["LD_PRELOAD"], self.hook_lib.relative_to(M2_DIR).as_posix())
        self.assertEqual(res["CUSTOM_DSP_CONFIG"], data_ini.relative_to(M2_DIR).as_posix())

    def test_kill_switch_contents(self) -> None:
        (self.sandbox / "contents" / "custom_dsp_off").write_text("", encoding="utf-8")
        res = self._run_wrapper(["SoundServiceFw", "sub_sm"])
        self.assertEqual(res["LD_PRELOAD"], "")

    def test_kill_switch_data_disabled(self) -> None:
        (self.sandbox / "data" / "custom_dsp" / "disabled").write_text("1\n", encoding="utf-8")
        res = self._run_wrapper(["SoundServiceFw", "sub_sm"])
        self.assertEqual(res["LD_PRELOAD"], "")

    def test_funcmgr_service_injects_preload_with_independent_bootcount(self) -> None:
        contents_ini = self.sandbox / "contents" / "WALKMAN" / "DSP" / "custom_dsp.ini"
        contents_ini.write_text("[DSP]\nusb_to_bt=1\n", encoding="utf-8")
        sysopt = self.sandbox / "system" / "vendor" / "sony" / "bin" / "custom_dsp_sysopt.sh"
        sysopt.write_text("#!/bin/sh\necho ran > \"$CUSTOM_DSP_ROOT/sysopt.txt\"\n", encoding="utf-8", newline="\n")
        sysopt.chmod(0o755)
        busybox = self.sandbox / "busybox"
        busybox.write_text("#!/bin/sh\necho \"$*\" >> \"$CUSTOM_DSP_ROOT/bb.txt\"\n", encoding="utf-8", newline="\n")
        busybox.chmod(0o755)
        env = {"PATH": str(self.sandbox) + os.pathsep + os.environ["PATH"]}

        res = self._run_wrapper(["FuncMgrServiceFw", "sub_sm"], env)
        self.assertEqual(res["LD_PRELOAD"], self.hook_lib.relative_to(M2_DIR).as_posix())
        self.assertEqual(res["CUSTOM_DSP_CONFIG"], contents_ini.relative_to(M2_DIR).as_posix())
        self.assertEqual((self.sandbox / "data" / "custom_dsp" / "bootcount_funcmgr").read_text(encoding="utf-8").strip(), "1")
        self.assertFalse((self.sandbox / "data" / "custom_dsp" / "bootcount").exists())
        self.assertFalse((self.sandbox / "data" / "custom_dsp" / "bootcount_bt").exists())
        time.sleep(0.05)
        self.assertFalse((self.sandbox / "sysopt.txt").exists())
        self.assertFalse((self.sandbox / "bb.txt").exists())

        # 3-strike bootcount auto-disables only funcmgr
        (self.sandbox / "data" / "custom_dsp" / "bootcount_funcmgr").write_text("3\n", encoding="utf-8", newline="\n")
        res = self._run_wrapper(["FuncMgrServiceFw", "sub_sm"])
        self.assertEqual(res["LD_PRELOAD"], "")
        self.assertTrue((self.sandbox / "data" / "custom_dsp" / "disabled_funcmgr").is_file())
        self.assertFalse((self.sandbox / "data" / "custom_dsp" / "disabled").exists())
        self.assertNotEqual(self._run_wrapper(["SoundServiceFw", "sub_sm"])["LD_PRELOAD"], "")

    def test_mediaplayer_service_injects_vfs_with_independent_bootcount(self) -> None:
        contents_ini = self.sandbox / "contents" / "WALKMAN" / "DSP" / "custom_dsp.ini"
        contents_ini.write_text("[DSP]\nopus_ogg=1\n", encoding="utf-8")
        vfs_lib = self.sandbox / "system" / "vendor" / "sony" / "lib" / "libOggOpusVfs.so"
        vfs_lib.write_bytes(b"ELF_VFS_MOCK")

        argv = [
            "MediaStoreService",
            "PlayerService",
            "userAndGroup=system,system",
            "capabilities=13",
            "nice=-5",
            "sub_sm",
        ]
        res = self._run_wrapper(argv)
        self.assertEqual(res["LD_PRELOAD"], vfs_lib.relative_to(M2_DIR).as_posix())
        self.assertNotIn("libCustomDspHook.so", res["LD_PRELOAD"])
        self.assertEqual(res["CUSTOM_DSP_CONFIG"], contents_ini.relative_to(M2_DIR).as_posix())
        self.assertEqual(
            (self.sandbox / "data" / "custom_dsp" / "bootcount_mediaplayer").read_text(encoding="utf-8").strip(),
            "1",
        )
        self.assertFalse((self.sandbox / "data" / "custom_dsp" / "bootcount").exists())

        # SoundServiceFw must still get libCustomDspHook.so and NOT libOggOpusVfs.so
        sound_res = self._run_wrapper(["SoundServiceFw", "sub_sm"])
        self.assertEqual(sound_res["LD_PRELOAD"], self.hook_lib.relative_to(M2_DIR).as_posix())
        self.assertNotIn("libOggOpusVfs.so", sound_res["LD_PRELOAD"])

        # 3-strike bootcount auto-disables only mediaplayer
        (self.sandbox / "data" / "custom_dsp" / "bootcount_mediaplayer").write_text("3\n", encoding="utf-8", newline="\n")
        res = self._run_wrapper(argv)
        self.assertEqual(res["LD_PRELOAD"], "")
        self.assertTrue((self.sandbox / "data" / "custom_dsp" / "disabled_mediaplayer").is_file())
        self.assertFalse((self.sandbox / "data" / "custom_dsp" / "disabled").exists())
        self.assertNotEqual(self._run_wrapper(["SoundServiceFw", "sub_sm"])["LD_PRELOAD"], "")

        # Missing VFS library fails safe without LD_PRELOAD
        (self.sandbox / "data" / "custom_dsp" / "disabled_mediaplayer").unlink()
        (self.sandbox / "data" / "custom_dsp" / "bootcount_mediaplayer").write_text("0\n", encoding="utf-8", newline="\n")
        vfs_lib.unlink()
        self.assertEqual(self._run_wrapper(argv)["LD_PRELOAD"], "")

        # Global kill-switch disables VFS injection
        vfs_lib.write_bytes(b"ELF_VFS_MOCK")
        (self.sandbox / "contents" / "custom_dsp_off").write_text("", encoding="utf-8")
        self.assertEqual(self._run_wrapper(argv)["LD_PRELOAD"], "")

    def test_bootcount_auto_disable_after_3_failures(self) -> None:
        bc_file = self.sandbox / "data" / "custom_dsp" / "bootcount"
        bc_file.write_text("3\n", encoding="utf-8", newline="\n")
        res = self._run_wrapper(["SoundServiceFw", "sub_sm"])
        self.assertEqual(res["LD_PRELOAD"], "")
        self.assertTrue((self.sandbox / "data" / "custom_dsp" / "disabled").is_file())

    def test_watchdog_resets_bootcount_when_alive(self) -> None:
        bc_file = self.sandbox / "data" / "custom_dsp" / "bootcount"
        bc_file.write_text("2\n", encoding="utf-8", newline="\n")
        res = self._run_wrapper(
            ["SoundServiceFw", "sub_sm"],
            extra_env={"CUSTOM_DSP_WATCHDOG_SEC": "1", "TEST_SLEEP_SEC": "2"},
        )
        self.assertEqual(res["LD_PRELOAD"], self.hook_lib.relative_to(M2_DIR).as_posix())
        self.assertEqual(bc_file.read_text(encoding="utf-8").strip(), "0")


class TestCustomDspIni(unittest.TestCase):
    def test_ini_defaults_present(self) -> None:
        text = DEFAULT_INI.read_text(encoding="utf-8")
        for expected in (
            "[DSP]",
            "bypass=off",
            "eq=off",
            "auto_preamp=on",
            "limiter=off",
            "crossfeed=off",
            "replaygain=off",
            "usb_to_bt=1",
            "ldac_24bit=1",
            "opus_ogg=1",
        ):
            self.assertIn(expected, text)

    def test_ini_accepted_by_c_parser(self) -> None:
        gcc = Path(r"C:\msys64\ucrt64\bin\gcc.exe")
        if not gcc.is_file():
            self.skipTest("MSYS2 UCRT64 gcc not available")
        harness_c = M2_DIR / f"_ini_check_{os.getpid()}.c"
        harness_exe = M2_DIR / f"_ini_check_{os.getpid()}.exe"
        try:
            harness_c.write_text(
                '#include "custom_dsp.h"\n'
                "#include <stdio.h>\n"
                "int main(int argc, char **argv) {\n"
                "    dsp_config cfg;\n"
                "    dsp_config_init(&cfg);\n"
                "    if (argc < 2) return 2;\n"
                "    if (dsp_parse_config_file(argv[1], &cfg) != DSP_OK) return 1;\n"
                "    if (dsp_config_validate(&cfg) != DSP_OK) return 3;\n"
                "    return 0;\n"
                "}\n",
                encoding="utf-8",
            )
            sources = [
                str(CUSTOM_DSP_DIR / name)
                for name in (
                    "peq.c",
                    "bs2b.c",
                    "autoeq_parser.c",
                    "rg_tag_parser.c",
                    "config_reload.c",
                    "hotkey_monitor.c",
                    "custom_dsp.c",
                )
            ]
            compile_proc = subprocess.run(
                [str(gcc), "-std=c99", f"-I{CUSTOM_DSP_DIR}", str(harness_c)]
                + sources
                + ["-lm", "-o", str(harness_exe)],
                capture_output=True,
                text=True,
            )
            self.assertEqual(compile_proc.returncode, 0, compile_proc.stderr)
            run_proc = subprocess.run([str(harness_exe), str(DEFAULT_INI)], capture_output=True, text=True)
            self.assertEqual(run_proc.returncode, 0, f"INI parse failed: {run_proc.stderr}")
        finally:
            harness_c.unlink(missing_ok=True)
            harness_exe.unlink(missing_ok=True)


class TestDspUiPatcher(unittest.TestCase):
    def test_fixed_slots_and_idempotence(self) -> None:
        fixture = bytearray(b"F" * 2500)
        fixture[:20] = b"\x7fELF\x01\x01\x01" + b"\0" * 11 + b"\x28\0"
        slots = []
        disposable = b"".join(b"// " + hashlib.sha256(bytes([i])).hexdigest().encode() + b"\n"
                              for i in range(12))
        for offset, compressed, name, anchors in (
            (30, True, "SoundEnhancementSetting.qml",
             b"Flickable {\n"
             b"height: (flickableAreaMaxHeight <= soundEnhancementSettingItems.height) ? flickableAreaMaxHeight : soundEnhancementSettingItems.height\n"
             b"Column {\nid: soundEnhancementSettingItems\n}\n}\n"),
            (1200, False, "MusicPlayerDefault.qml", b"    PlayerMetaDataArea {\n}\n"),
        ):
            source = b"// Test fixture\nimport QtQuick 2.3\nItem {\n" + disposable + anchors + b"}\n"
            body = (struct.pack(">I", len(source)) + zlib.compress(source) if compressed else source)
            fixture[offset:offset + 4 + len(body)] = struct.pack(">I", len(body)) + body
            expected = ui_patcher.inject(source, name)
            if not compressed:
                expected = expected.ljust(len(body), b" ")
            slots.append(ui_patcher.Slot(name, offset, len(body),
                                       hashlib.sha256(source).hexdigest(),
                                       hashlib.sha256(expected).hexdigest(), compressed))
        with patch.object(ui_patcher, "SLOTS", slots), patch.object(ui_patcher, "BYTE_PATCHES", ()):
            output = ui_patcher.patch_player(fixture)
            self.assertEqual(len(output), len(fixture))
            self.assertEqual(ui_patcher.patch_player(output), output)
            self.assertIn(b"CustomDspSettingsEntry.qml", ui_patcher.decode_slot(output, slots[0]))
            self.assertIn(b"CustomDspQuickToggle.qml", ui_patcher.decode_slot(output, slots[1]))
            lo, hi = slots
            self.assertEqual(output[lo.offset + 4 + lo.size:hi.offset],
                             fixture[lo.offset + 4 + lo.size:hi.offset])
            with self.assertRaisesRegex(ValueError, "partial"):
                ui_patcher.patch_player(output[:hi.offset] + fixture[hi.offset:])
            broken = bytearray(output)
            broken[lo.offset + 8] ^= 0xff
            with self.assertRaisesRegex(ValueError, "zlib"):
                ui_patcher.patch_player(broken)

    def test_todac_bt_unlock_byte_patch(self) -> None:
        bp = ui_patcher.BYTE_PATCHES[0]
        self.assertEqual(bp.offset, 0x2A3CB4)
        self.assertEqual(bp.context_offset, 0x2A3CAE)
        local_bp = ui_patcher.BytePatch(
            bp.name, 0x46, 0x40, bp.context, bp.original, bp.patched
        )
        fixture = bytearray(b"\0" * 128)
        fixture[:20] = b"\x7fELF\x01\x01\x01" + b"\0" * 11 + b"\x28\0"
        fixture[0x40:0x46] = bp.context
        fixture[0x46:0x48] = bp.original

        with patch.object(ui_patcher, "SLOTS", ()), patch.object(ui_patcher, "BYTE_PATCHES", (local_bp,)):
            patched = ui_patcher.patch_player(fixture)
            self.assertEqual(patched[0x46:0x48], bp.patched)
            # Idempotent when already patched
            self.assertEqual(ui_patcher.patch_player(patched), patched)

            bad_ctx = bytearray(fixture)
            bad_ctx[0x40] ^= 0xFF
            with self.assertRaisesRegex(ValueError, "context"):
                ui_patcher.patch_player(bad_ctx)

            bad_op = bytearray(fixture)
            bad_op[0x46:0x48] = b"\xaa\xbb"
            with self.assertRaisesRegex(ValueError, "unexpected bytes"):
                ui_patcher.patch_player(bad_op)

            with self.assertRaisesRegex(ValueError, "truncated"):
                ui_patcher.patch_player(fixture[:0x47])

    def test_custom_dsp_panel_qml_es5_and_usb_to_bt(self) -> None:
        qml = (M2_DIR / "ui" / "CustomDspPanel.qml").read_text(encoding="utf-8")
        for needle in (
            "property bool usbToBt",
            "usb_to_bt",
            "USB DAC -> BT TX",
            "property bool ldac24Bit",
            "ldac_24bit",
            "24-bit LDAC (S32_LE)",
            "S32_LE (24-bit LDAC)",
            "live.usb_in",
            "USB DAC -> Bluetooth (",
            "USB DAC -> 3.5mm Wired",
            "property bool opusOgg",
            "opus_ogg",
            "Opus / Ogg Vorbis (VFS)",
            "file:///tmp/custom_dsp_vfs_codec.json",
            "vfsCodec",
            "-bit VFS)",
        ):
            self.assertIn(needle, qml)
        # Strict Qt 5.3 / 5.6 ES5 check: no let, const, arrow functions, or template literals
        self.assertIsNone(re.search(r"\b(let|const)\b|=>|`|\\?\\.", qml))

    def test_device_player_uses_screen_local_loaders_and_one_sound_entry(self) -> None:
        original = (REPO_ROOT / "extracted" / "mrw_a50_port" / "rootfs_system" /
                    "vendor" / "sony" / "bin" / "HgrmMediaPlayerApp")
        if not original.is_file():
            self.skipTest("local A50-port player not extracted")
        stock = original.read_bytes()
        patched = ui_patcher.patch_player(stock)
        self.assertEqual(len(patched), 9_055_736)
        self.assertEqual(patched[0x2A3CAE:0x2A3CB6], bytes.fromhex("04003100a7000400"))
        self.assertEqual(patched[0x29199A:0x29199E], bytes.fromhex("03380128"))
        self.assertEqual(patched[0x291BCE:0x291BD2], bytes.fromhex("03380128"))
        self.assertEqual(patched[0x2AA432:0x2AA436], bytes.fromhex("c11e0029"))
        self.assertEqual(ui_patcher.patch_player(patched), patched)
        for slot in ui_patcher.SLOTS:
            with self.subTest(slot=slot.name):
                qml = ui_patcher.decode_slot(patched, slot)
                if slot.patched is None:
                    self.assertEqual(qml, ui_patcher.decode_slot(stock, slot))
                    self.assertNotIn(b"CustomDsp", qml)
                elif slot.name == "SettingTop.qml":
                    self.assertNotIn(b'SettingItemCategory {\nvisible: isNotSettingForDac\ntitle: qsTr("230000")', qml)
                elif slot.name.startswith("MusicPlayerDefault"):
                    self.assertIn(b"CustomDspQuickToggle.qml", qml)
                    self.assertIn(b".is_activated", qml)
                elif slot.name == "SoundSettingHeader.qml":
                    self.assertEqual(qml.count(b"CustomDspSettingsEntry.qml"), 1)
                    self.assertIn(b"height: 90", qml)
                    self.assertIn(b"width: 148; height: 54", qml)
                    self.assertIn(b"y: (main_separator.y - height) / 2; clip: true", qml)
                    self.assertIn(b"onLoaded: item.shortcut = true", qml)
                elif slot.name == "DcPhaseLinearizer.qml":
                    self.assertIn(b"ListModel{id:cl}", qml)
                    self.assertIn(b'qsTranslate("QObject"', qml)
                    self.assertIn(b'replace("B","C")', qml)
                else:
                    self.assertEqual(slot.name, "SoundEnhancementSetting.qml")
                    self.assertEqual(qml.count(b"CustomDspSettingsEntry.qml"), 1)
                    self.assertIn(b"Item { width: 480; height: 84\nLoader { anchors.fill: parent", qml)
                    self.assertIn(b'anchors.bottom: parent.bottom; source: "qrc:/assets/images/separator_sub2.png"', qml)

    def test_device_player_combined_with_v221_bt_info(self) -> None:
        original = (REPO_ROOT / "extracted" / "mrw_a50_port" / "rootfs_system" /
                    "vendor" / "sony" / "bin" / "HgrmMediaPlayerApp")
        if not original.is_file():
            self.skipTest("local A50-port player not extracted")
        stock = original.read_bytes()
        patched = deploy_m2_adb.patch_player_all(stock)
        self.assertEqual(len(patched), 9_055_736)
        for slot in ui_patcher.SLOTS:
            qml = ui_patcher.decode_slot(patched, slot)
            if slot.patched is not None and slot.name not in ("SettingTop.qml", "DcPhaseLinearizer.qml"):
                self.assertIn(b"CustomDsp", qml)
        v221 = deploy_m2_adb.v221_bt
        comp_len, raw_len = struct.unpack_from(">II", patched, v221.INFO_HEADER)
        dec = zlib.decompressobj()
        bt_qml = dec.decompress(patched[v221.INFO_ZLIB:v221.INFO_ZLIB + comp_len - 4]).decode("utf-8")
        self.assertTrue(dec.eof)
        self.assertFalse(dec.unused_data)
        self.assertEqual(len(bt_qml.encode("utf-8")), raw_len)
        self.assertNotIn("V221Bt", bt_qml)
        self.assertIn("model: base.infomation", bt_qml)
        self.assertIn("item.output_device_id === 4", bt_qml)
        self.assertIn('xhr.open("GET", "file:///tmp/v221_bt_info.json", true)', bt_qml)
        self.assertIn("Copyright 2015-2016 Sony Corporation", bt_qml)
        settings = next(slot for slot in ui_patcher.SLOTS if slot.name == "SettingTop.qml")
        settings_qml = ui_patcher.decode_slot(patched, settings)
        self.assertIn(b'title: qsTr("230004") + viewstyle.empty_string\n'
                      b'onClicked: goToBTInformation()', settings_qml)
        self.assertNotIn(b'SettingItemCategory {\nvisible: isNotSettingForDac\ntitle: qsTr("230000")', settings_qml)

    @unittest.skipUnless(shutil.which("node"), "Node.js not available")
    def test_dsp_writes_are_optimistic_serialized_and_ignore_stale_polls(self) -> None:
        source = (M2_DIR / "ui" / "DspConfig.qml").read_text(encoding="utf-8")
        functions = "\n".join(re.findall(r"^    function .*?^    }", source, re.M | re.S))
        checks = """
const assert = require("node:assert/strict");
let ready = true, busy = false, reading = false, revision = 0, error = "";
let sourceText = "bypass=off\\neq=on\\n", settledText = sourceText, pending = [];
const config = {value}, dataUrl = "data", contentsUrl = "media";
const settle = {running: false, stop() { this.running = false; }, restart() { this.running = true; }};
const requests = [];
class XMLHttpRequest {
    static DONE = 4;
    open(method, url, async) {
        assert.equal(async, true);
        this.method = method;
        this.url = url;
    }
    send(body) { requests.push([this, body]); }
}
function reply(method, text, body) {
    const [xhr, sent] = requests.shift();
    assert.equal(xhr.method, method);
    if (method === "PUT") assert.equal(sent, body);
    xhr.responseText = text;
    xhr.readyState = XMLHttpRequest.DONE;
    xhr.onreadystatechange();
}
const original = sourceText;
refresh(); // The first GET is still in flight when the user taps.
toggle("bypass", false);
assert.equal(value("bypass"), "on");
reply("GET", original);
assert.equal(value("bypass"), "on");
reply("GET", original);
toggle("eq", true); // Queue this tap while the first PUT is in flight.
assert.equal(value("eq"), "off");
const first = "bypass=on\\neq=on\\n", second = "bypass=on\\neq=off\\n";
reply("PUT", "", first);
reply("GET", first);
reply("GET", ""); // No mirror INI.
assert.equal(sourceText, second); // The first read-back must not undo the queued tap.
reply("GET", first);
reply("PUT", "", second);
reply("GET", second);
reply("GET", "");
assert.equal(sourceText, second);
assert.equal(busy, false);
refresh();
assert.equal(requests.length, 0); // Keep the poll paused until writes settle.
// Keys containing digits (e.g. ldac_24bit) must parse, toggle, and deduplicate cleanly.
sourceText = "bypass=off\\nldac_24bit=0\\nldac_24bit=0\\n";
assert.equal(value("ldac_24bit", "1"), "0");
const healed = edit(sourceText, "ldac_24bit", "1");
assert.equal(healed, "bypass=off\\nldac_24bit=1\\n");
sourceText = healed;
assert.equal(value("ldac_24bit", "0"), "1");
"""
        proc = subprocess.run(["node", "-"], input=functions + checks, text=True, capture_output=True)
        self.assertEqual(proc.returncode, 0, proc.stderr)


class TestDeployM2Adb(unittest.TestCase):
    def test_cli_help(self) -> None:
        proc = subprocess.run([sys.executable, str(DEPLOY_PY), "--help"], capture_output=True, text=True)
        self.assertEqual(proc.returncode, 0)
        for flag in ("--install", "--uninstall", "--rollback", "--status", "--test-arm",
                     "--force-config", "--skip-preflight", "--version", "--logwrapper"):
            self.assertIn(flag, proc.stdout)

    def test_force_config_requires_install(self) -> None:
        proc = subprocess.run(
            [sys.executable, str(DEPLOY_PY), "--status", "--force-config"], capture_output=True, text=True
        )
        self.assertEqual(proc.returncode, 2)
        self.assertIn("--force-config requires --install", proc.stderr)

    def test_test_arm_cleans_up_on_failure(self) -> None:
        calls: List[List[str]] = []

        def fake_runner(cmd, capture_output=True, text=True, check=False):
            calls.append(cmd)
            joined = " ".join(cmd)
            if "LD_BIND_NOW=1" in joined:
                # The older device reports transport success even if the command fails.
                return shell_reply(cmd, "custom DSP tests: PASS\n", 1)
            return shell_reply(cmd)

        adb = deploy_m2_adb.AdbClient(runner=fake_runner)
        rc = deploy_m2_adb.cmd_test_arm(adb)
        self.assertEqual(rc, 1)
        arm_command = next(c[-1] for c in calls if "LD_BIND_NOW=1" in c[-1])
        work = re.search(r"/tmp/nw-a40-dsp-[a-f0-9]+", arm_command).group()
        self.assertIn(f"LD_PRELOAD='{work}/libCustomDspHook.so'", arm_command)
        self.assertIn(f"busybox rm -rf '{work}'", calls[-1][-1])

    def test_preflight_validates_arch_kernel_files_disk_and_runs_test(self) -> None:
        rows = "Filesystem 1K-blocks Used Available Use% Mounted on\n"
        mount = {"/system": 4096, "/data": 2048}
        for fault in (None, "arch", "kernel", "file", "/system", "/data", "runtime"):
            with self.subTest(fault=fault):
                def fake_runner(cmd, **kwargs):
                    script = cmd[-1]
                    out = ""
                    if "uname -m" in script:
                        out = "i686" if fault == "arch" else "armv7l"
                    elif "uname -r" in script:
                        out = "5.10.0" if fault == "kernel" else "3.10.26"
                    elif "echo yes" in script:
                        out = "" if fault == "file" else "yes"
                    elif "df -k " in script:
                        path = next(p for p in mount if "df -k " + p in script)
                        out = rows + f"/dev/long\n 65536 32768 {mount[path] - (fault == path)} 33% {path}"
                    return shell_reply(cmd, out)

                adb = deploy_m2_adb.AdbClient(runner=fake_runner)
                with patch.object(deploy_m2_adb, "cmd_test_arm", return_value=int(fault == "runtime")) as arm:
                    if fault is None:
                        deploy_m2_adb.preflight(adb)
                        arm.assert_called_once_with(adb)
                    else:
                        with patch.object(adb, "remount_system") as remount:
                            with self.assertRaisesRegex(deploy_m2_adb.AdbError, "Pre-flight"):
                                deploy_m2_adb.cmd_install(adb)
                            remount.assert_not_called()
                        self.assertEqual(arm.call_count, int(fault == "runtime"))

    def run_install(self, existing=(), force_config=False, has_contents=True,
                    reinstall=False, rollback=False, actual_version=None,
                    remount_error="", sync_error="", fail_verification=False) -> List[str]:
        expected_hashes = {
            deploy_m2_adb.DEVICE_CORE_SO: deploy_m2_adb.sha256_file(CUSTOM_DSP_DIR / "libCustomDsp.so"),
            deploy_m2_adb.DEVICE_HOOK_SO: deploy_m2_adb.sha256_file(CUSTOM_DSP_DIR / "libCustomDspHook.so"),
            deploy_m2_adb.DEVICE_HAGODAEMON: deploy_m2_adb.sha256_file(WRAPPER_SH),
            deploy_m2_adb.DEVICE_SYSOPT: deploy_m2_adb.sha256_file(SYSOPT_SH),
        }
        original, patched = b"original-player", b"patched-player"
        original_hash = hashlib.sha256(original).hexdigest()
        player = deploy_m2_adb.DEVICE_PLAYER
        backup = deploy_m2_adb.DEVICE_PLAYER_REAL
        prop = deploy_m2_adb.DEVICE_VERSION
        prop_backup = deploy_m2_adb.DEVICE_VERSION_REAL
        original_prop = (b"ro.sony.version=2.20\r\nro.sony.swid=03.01.E.2.20.00\r\n"
                         b"keep=2.20\nro.sony.version=2.20\nro.sony.swid=03.01.E.2.20.00")
        previous_prop = original_prop.replace(b"=2.20", b"=2.29").replace(b"E.2.20", b"E.2.29")
        files = {prop: previous_prop if reinstall else original_prop}
        modes = {prop: "600 0 0"}
        if reinstall:
            files[prop_backup] = original_prop
            modes[prop_backup] = modes[prop]
        expected_hashes[player] = original_hash
        if reinstall:
            expected_hashes[backup] = original_hash
            expected_hashes[player] = hashlib.sha256(patched).hexdigest()
        calls: List[str] = []

        def fake_runner(cmd, capture_output=True, text=True, check=False):
            joined = " ".join(cmd)
            calls.append(joined)
            if remount_error and "mount -o remount,ro /system" in joined:
                return shell_reply(cmd, remount_error, remote_status=1)
            if sync_error and cmd[-1].startswith("( sync );"):
                return shell_reply(cmd, sync_error, remote_status=1)
            stdout = ""
            if " pull " in joined:
                if cmd[-2] == prop:
                    Path(cmd[-1]).write_bytes(files[prop])
                else:
                    self.assertEqual(cmd[-2], backup if reinstall else player)
                    Path(cmd[-1]).write_bytes(original)
            if "push" in cmd and cmd[-1].endswith(".payload"):
                files[cmd[-1]] = Path(cmd[-2]).read_bytes()
                modes[cmd[-1]] = "644 0 0"
            if "readlink /build.prop" in joined:
                stdout = prop
            if "stat -c '%a %u %g'" in joined:
                path = re.search(r"stat -c '%a %u %g' '([^']+)'", joined)[1]
                stdout = modes[path]
            if "then echo present; else echo missing" in joined:
                stdout = "present" if prop_backup in files else "missing"
            for operation in ("cp -p", "ln", "mv", "cat"):
                pattern = rf"busybox {operation} '(/system/build\.prop[^']*)' '(/system/build\.prop[^']*)'"
                if operation == "cat":
                    pattern = r"cat '(/system/build\.prop[^']*)' > '(/system/build\.prop[^']*)'"
                match = re.search(pattern, joined)
                if match:
                    src, dst = match.groups()
                    if dst == prop_backup:
                        self.assertNotIn(dst, files)
                    files[dst] = files[src]
                    if operation != "cat":
                        modes[dst] = modes[src]
            if " push " in joined and (
                    cmd[-1].startswith(deploy_m2_adb.DEVICE_UI_DIR + "/") or
                    cmd[-1].endswith(".custom-dsp-new")):
                expected_hashes[cmd[-1]] = deploy_m2_adb.sha256_file(Path(cmd[-2]))
            if f"cp -p '{player}' '{backup}'" in joined:
                expected_hashes[backup] = expected_hashes[player]
            if f"mv '{player}.custom-dsp-new' '{player}'" in joined:
                expected_hashes[player] = ("0" * 64 if fail_verification else
                                           expected_hashes[f"{player}.custom-dsp-new"])
            if "echo exists" in joined:
                stdout = "exists\n" if any(f"'{p}'" in joined for p in existing) else "missing\n"
            if "if [ -d /contents ]; then echo yes; fi" in joined and has_contents:
                stdout = "yes\n"
            for remote, digest in expected_hashes.items():
                if f"sha256sum '{remote}'" in joined:
                    stdout = f"{digest}  {remote}\n"
                    break
            for remote, data in files.items():
                if f"sha256sum '{remote}'" in joined:
                    stdout = f"{hashlib.sha256(data).hexdigest()}  {remote}\n"
                    break
            if f"mv '{backup}' '{player}'" in joined:
                expected_hashes[player] = expected_hashes.pop(backup)
            return shell_reply(cmd, stdout)

        adb = deploy_m2_adb.AdbClient(runner=fake_runner)
        with patch.object(deploy_m2_adb, "patch_player_all", return_value=patched) as patcher, \
             patch.object(deploy_m2_adb, "_prepare_v221_bt_patches", return_value=([], [])), \
             patch.object(deploy_m2_adb, "LOGWRAPPER", M2_DIR / "missing-logwrapper"), \
             patch.object(deploy_m2_adb, "OGG_OPUS_VFS_DIR", M2_DIR / "missing-vfs"):
            rc = deploy_m2_adb.cmd_install(adb, force_config=force_config, skip_preflight=True,
                                           version=actual_version)
            patcher.assert_called_once_with(original)
        self.assertEqual(rc, 0)
        self.assertEqual(files[prop_backup], original_prop)
        stamped_version = (actual_version if actual_version is not None
                           else (M2_DIR / "VERSION").read_text(encoding="utf-8").strip())
        self.assertEqual(files[prop].count(f"ro.sony.version={stamped_version}".encode()), 2)
        self.assertEqual(files[prop].count(f"ro.sony.swid=03.01.E.{stamped_version}.00".encode()), 2)
        self.assertIn(b"keep=" + (b"2.29" if reinstall else b"2.20"), files[prop])
        self.assertEqual(modes[prop], "600 0 0")
        if rollback:
            self.assertEqual(deploy_m2_adb.cmd_uninstall(adb), 0)
            self.assertEqual(files[prop], original_prop)
            self.assertEqual(modes[prop], modes[prop_backup])
        return calls

    def test_explicit_missing_logwrapper_fails_before_adb_preflight(self) -> None:
        adb = Mock(spec=deploy_m2_adb.AdbClient)
        with self.assertRaisesRegex(FileNotFoundError, "missing-logwrapper"):
            deploy_m2_adb.cmd_install(adb, logwrapper=M2_DIR / "missing-logwrapper")
        self.assertFalse(adb.mock_calls)

    def test_logwrapper_install_reinstall_rollback_and_status(self) -> None:
        for path, mounts in (("/bin/logwrapper", "/ ro,relatime\n/system rw"),
                             ("/system/bin/logwrapper", "/ ro\n/system rw")):
            with self.subTest(path=path):
                adb = Mock(spec=deploy_m2_adb.AdbClient)
                stock = b"stock-logwrapper"
                files = {path: stock}
                backup = f"{path}.real"
                adb.remote_sha256.side_effect = lambda name: (
                    hashlib.sha256(files[name]).hexdigest() if name in files else None)
                adb.push.side_effect = lambda local, remote: files.update({remote: local.read_bytes()})

                def shell(script, check=True):
                    if "readlink -f" in script:
                        return path
                    if "then echo present; else echo missing" in script:
                        return "missing"
                    if "/proc/mounts" in script:
                        return mounts
                    if "VmRSS:" in script:
                        return "360 KiB across 2 processes"
                    actions = re.findall(r"busybox (ln|cp -p|mv) '([^']+)' '([^']+)'", script)
                    for op, src, dest in actions:
                        if op == "ln":
                            self.assertNotIn(dest, files)
                        files[dest] = files.pop(src) if op == "mv" else files[src]
                    return ""

                adb.shell.side_effect = shell
                with TemporaryDirectory(prefix=".logwrapper-test-", dir=M2_DIR) as scratch:
                    binary = Path(scratch) / "logwrapper"
                    binary.write_bytes(b"custom v1")
                    deploy_m2_adb._deploy_logwrapper(adb, binary)
                    self.assertEqual(files[path], binary.read_bytes())
                    calls = [call.args[0] for call in adb.shell.call_args_list]
                    preflight = next(i for i, call in enumerate(calls) if "exit 42" in call)
                    replace = next(i for i, call in enumerate(calls) if "busybox mv" in call)
                    self.assertLess(preflight, replace)
                    self.assertTrue(any("chmod 0755" in call for call in calls[preflight + 1:replace]))
                    self.assertEqual("mount -o remount,rw /" in calls, path.startswith("/bin/"))
                    self.assertEqual("sync && mount -o remount,ro /" in calls, path.startswith("/bin/"))
                    self.assertEqual(deploy_m2_adb._logwrapper_status(adb),
                                     "custom (stock backup present); RSS 360 KiB across 2 processes")
                    binary.write_bytes(b"custom v2")
                    deploy_m2_adb._deploy_logwrapper(adb, binary)
                    self.assertEqual(files[path], binary.read_bytes())
                    self.assertEqual(files[backup], stock)
                    deploy_m2_adb.cmd_uninstall(adb)
                    self.assertEqual(files[path], stock)
                    self.assertTrue(deploy_m2_adb._logwrapper_status(adb).startswith("stock;"))

    def test_failed_logwrapper_preflight_does_not_replace_stock(self) -> None:
        adb = Mock(spec=deploy_m2_adb.AdbClient)
        binary = M2_DIR / "VERSION"
        digest = deploy_m2_adb.sha256_file(binary)
        adb.remote_sha256.side_effect = lambda path: (
            digest if path.startswith("/tmp/") else
            None if path.endswith(".real") else "a" * 64
        )

        def shell(script, check=True):
            if "readlink -f" in script:
                return "/bin/logwrapper"
            if "exit 42" in script:
                raise deploy_m2_adb.AdbError("candidate failed")
            return ""

        adb.shell.side_effect = shell
        with self.assertRaisesRegex(deploy_m2_adb.AdbError, "candidate failed"):
            deploy_m2_adb._deploy_logwrapper(adb, binary)
        calls = [call.args[0] for call in adb.shell.call_args_list]
        self.assertFalse(any("remount" in call or "busybox mv" in call for call in calls))
        self.assertIn("busybox rm -rf '/tmp/", adb.shell.call_args.args[0])

    def test_version_reinstall_keeps_first_backup_and_rollback_restores_exact_bytes(self) -> None:
        self.run_install(reinstall=True, rollback=True, actual_version="2.31")

    def test_version_rejects_conflicting_sony_property_lines(self) -> None:
        with self.assertRaisesRegex(deploy_m2_adb.AdbError, "inconsistent"):
            deploy_m2_adb._version_bytes(
                b"ro.sony.version=2.20\nro.sony.version=2.25\nro.sony.swid=03.01.E.2.20.00\n",
                "2.30",
            )

    def test_install_verifies_sha_and_remounts_ro(self) -> None:
        calls = self.run_install()
        self.assertTrue(any("mount -o remount,rw /system" in c for c in calls))
        sync = next(i for i, c in enumerate(calls) if "( sync );" in c)
        mount = next(i for i, c in enumerate(calls) if "mount -o remount,ro /system" in c)
        self.assertLess(sync, mount)
        self.assertTrue(any("if [ ! -e '/system/vendor/sony/bin/hagodaemon.real' ]" in c for c in calls))
        self.assertTrue(any("cp -p" in c and deploy_m2_adb.DEVICE_PLAYER_REAL in c for c in calls))
        for name in deploy_m2_adb.UI_FILES:
            self.assertTrue(any(" push " in c and c.endswith(f"{deploy_m2_adb.DEVICE_UI_DIR}/{name}") for c in calls))
        self.assertTrue(any(f"chmod 0660 '{deploy_m2_adb.DEVICE_DATA_INI}'" in c for c in calls))
        for path in (deploy_m2_adb.DEVICE_DATA_INI, deploy_m2_adb.DEVICE_CONTENTS_INI):
            self.assertTrue(any(" push " in c and c.endswith(path) for c in calls))

    def test_install_succeeds_when_synced_read_only_remount_is_busy(self) -> None:
        output = io.StringIO()
        with redirect_stdout(output):
            self.run_install(remount_error="mount: /system: Device or resource busy")
        self.assertIn("[install] Note: /system busy until reboot (synced); reboot to remount ro cleanly",
                      output.getvalue())

    def test_install_does_not_ignore_other_remount_or_sync_failures(self) -> None:
        with self.assertRaisesRegex(deploy_m2_adb.AdbError, "Permission denied"):
            self.run_install(remount_error="mount: /system: Permission denied")
        with self.assertRaisesRegex(deploy_m2_adb.AdbError, "sync: Device or resource busy"):
            self.run_install(sync_error="sync: Device or resource busy")

    def test_busy_remount_does_not_hide_failed_install_verification(self) -> None:
        with self.assertRaisesRegex(deploy_m2_adb.AdbError, "SHA-256 mismatch"):
            self.run_install(fail_verification=True, remount_error="mount: Device or resource busy")

    def test_reinstall_patches_backup_without_overwriting_it(self) -> None:
        calls = self.run_install(reinstall=True)
        self.assertTrue(any(f" pull {deploy_m2_adb.DEVICE_PLAYER_REAL} " in c for c in calls))
        self.assertFalse(any("cp -p" in c and deploy_m2_adb.DEVICE_PLAYER_REAL in c for c in calls))

    def test_install_preserves_each_existing_config(self) -> None:
        data, contents = deploy_m2_adb.DEVICE_DATA_INI, deploy_m2_adb.DEVICE_CONTENTS_INI
        for existing, missing in ((data, contents), (contents, data)):
            with self.subTest(existing=existing):
                calls = self.run_install(existing=(existing,))
                self.assertFalse(any(" push " in c and c.endswith(existing) for c in calls))
                self.assertFalse(any(f"chmod 0644 '{existing}'" in c for c in calls))
                self.assertTrue(any(" push " in c and c.endswith(missing) for c in calls))

    def test_install_force_overwrites_existing_configs(self) -> None:
        paths = (deploy_m2_adb.DEVICE_DATA_INI, deploy_m2_adb.DEVICE_CONTENTS_INI)
        calls = self.run_install(existing=paths, force_config=True)
        for path in paths:
            self.assertTrue(any(" push " in c and c.endswith(path) for c in calls))

    def test_install_skips_contents_when_unavailable(self) -> None:
        calls = self.run_install(has_contents=False)
        self.assertFalse(any(deploy_m2_adb.DEVICE_CONTENTS_DIR in c for c in calls))

    def test_uninstall_restores_backup_and_remounts_ro(self) -> None:
        calls: List[str] = []

        def fake_runner(cmd, capture_output=True, text=True, check=False):
            joined = " ".join(cmd)
            calls.append(joined)
            stdout = "yes\n" if "echo yes" in joined else ""
            if "sha256sum" in joined:
                stdout = "a" * 64 + "  player\n"
            if "then echo present; else echo missing" in joined:
                stdout = "missing"
            return shell_reply(cmd, stdout)

        adb = deploy_m2_adb.AdbClient(runner=fake_runner)
        rc = deploy_m2_adb.cmd_uninstall(adb)
        self.assertEqual(rc, 0)
        self.assertTrue(any("mv '/system/vendor/sony/bin/hagodaemon.real' '/system/vendor/sony/bin/hagodaemon'" in c for c in calls))
        self.assertTrue(any(f"mv '{deploy_m2_adb.DEVICE_PLAYER_REAL}' '{deploy_m2_adb.DEVICE_PLAYER}'" in c for c in calls))
        self.assertTrue(any(f"busybox rm -rf '{deploy_m2_adb.DEVICE_UI_DIR}'" in c for c in calls))
        self.assertTrue(any("mount -o remount,ro /system" in c for c in calls))

    def test_status_parses_maps(self) -> None:
        sample_maps = (
            "b6e00000-b6e10000 r-xp 00000000 b3:10 123 /system/vendor/sony/lib/libCustomDspHook.so\n"
            "b6d00000-b6d20000 r-xp 00000000 b3:10 124 /system/vendor/sony/lib/libCustomDsp.so\n"
        )
        parsed = deploy_m2_adb.parse_soundservice_maps(sample_maps)
        self.assertTrue(parsed["hook_loaded"])
        self.assertTrue(parsed["core_loaded"])

    def test_status_reports_persisted_version_and_reboot_needed(self) -> None:
        def fake_runner(cmd, **kwargs):
            if "busybox grep -E '^ro" in cmd[-1]:
                return shell_reply(cmd, "ro.sony.version=2.30\nro.sony.swid=03.01.E.2.30.00")
            if "getprop ro.sony.version" in cmd[-1]:
                return shell_reply(cmd, "2.20")
            return shell_reply(cmd)

        with redirect_stdout(io.StringIO()) as stdout:
            self.assertEqual(deploy_m2_adb.cmd_status(deploy_m2_adb.AdbClient(runner=fake_runner)), 0)
        self.assertIn("2.30 (running: 2.20; reboot to apply)", stdout.getvalue())

    def test_status_reports_bt_transmitter_and_v221_fields(self) -> None:
        v221 = deploy_m2_adb.v221_bt

        def fake_runner(cmd, **kwargs):
            script = cmd[-1]
            if "busybox grep -E '^ro" in script:
                return shell_reply(cmd, "ro.sony.version=2.30\nro.sony.swid=03.01.E.2.30.00")
            if "getprop ro.sony.version" in script:
                return shell_reply(cmd, "2.30")
            if "bt_pid=" in script:
                return shell_reply(
                    cmd,
                    "backup=yes\nwrapper=#!/system/bin/sh\ncore=yes\nhook=yes\n"
                    "pid=123\nSS_MAP=/system/vendor/sony/lib/libCustomDspHook.so\n"
                    "bt_pid=456\nBT_MAP=/system/vendor/sony/lib/libCustomDspHook.so\n",
                )
            if f"sha256sum '{deploy_m2_adb.DEVICE_TX_SO}'" in script:
                return shell_reply(cmd, f"{v221.TX_BASE}  tx\n")
            if f"sha256sum '{deploy_m2_adb.DEVICE_MW_SO}'" in script:
                return shell_reply(cmd, f"{v221.MW_BASE}  mw\n")
            return shell_reply(cmd)

        with redirect_stdout(io.StringIO()) as stdout:
            self.assertEqual(deploy_m2_adb.cmd_status(deploy_m2_adb.AdbClient(runner=fake_runner)), 0)
        text = stdout.getvalue()
        self.assertIn("BtTransmitterService PID: 456", text)
        self.assertIn("bt: libCustomDspHook   : LOADED", text)
        self.assertIn("v2.21 LDAC HQ          : active (HQ 990 kbps)", text)
        self.assertIn("v2.21 LDAC HQ labels   : 0/13 patched", text)
        self.assertIn("v2.21 BT Info UI       :", text)

    def test_v221_ldac_and_qm_install_and_rollback(self) -> None:
        v221 = deploy_m2_adb.v221_bt
        tx_orig, tx_patched = b"tx-v220", b"tx-hq"
        mw_orig, mw_patched = b"mw-v220", b"mw-hq"
        qm_orig = {loc: f"qm-{loc}".encode() for loc in v221.QM_HASHES}
        qm_patched = {loc: f"qm-hq-{loc}".encode() for loc in v221.QM_HASHES}
        files = {
            deploy_m2_adb.DEVICE_TX_SO: tx_orig,
            deploy_m2_adb.DEVICE_MW_SO: mw_orig,
            **{f"{deploy_m2_adb.DEVICE_TRANSLATIONS_DIR}/HgrmMediaPlayerApp_{loc}.qm": qm_orig[loc]
               for loc in v221.QM_HASHES},
        }
        calls: List[str] = []

        def fake_runner(cmd, **kwargs):
            joined = " ".join(cmd)
            calls.append(joined)
            stdout = ""
            if " pull " in joined:
                Path(cmd[-1]).write_bytes(files[cmd[-2]])
            elif " push " in joined:
                files[cmd[-1]] = Path(cmd[-2]).read_bytes()
            elif "then echo present; else echo missing" in joined:
                stdout = "missing\n"
            elif "if [ -d '/system/vendor/sony/translations/.m2_backup' ]; then echo yes; fi" in joined:
                prefix = f"{deploy_m2_adb.DEVICE_TRANSLATIONS_BACKUP}/"
                if any(k.startswith(prefix) for k in files):
                    stdout = "yes\n"
            else:
                for op in ("cp -p", "mv"):
                    m = re.search(rf"busybox {op} '([^']+)' '([^']+)'", joined)
                    if m:
                        src, dst = m.groups()
                        files[dst] = files.pop(src) if op == "mv" else files[src]
                        break
                for remote, data in list(files.items()):
                    if f"sha256sum '{remote}'" in joined:
                        stdout = f"{hashlib.sha256(data).hexdigest()}  {remote}\n"
                        break
            return shell_reply(cmd, stdout)

        adb = deploy_m2_adb.AdbClient(runner=fake_runner)
        with patch.object(v221, "check"), \
             patch.object(v221, "ldac_changes", side_effect=lambda d, n: ("c",) if d in (tx_orig, mw_orig) else ()), \
             patch.object(v221, "patch", side_effect=lambda d, n, c: tx_patched if n == v221.TX else mw_patched), \
             patch.object(v221, "label_patch", side_effect=lambda d, n: (qm_patched[n[len("HgrmMediaPlayerApp_"):-3]], [])):
            with TemporaryDirectory(prefix=".m2-v221-", dir=M2_DIR) as scratch:
                so_patches, qm_patches = deploy_m2_adb._prepare_v221_bt_patches(adb, Path(scratch))
                self.assertEqual(len(so_patches), 2)
                self.assertEqual(len(qm_patches), 13)
                # Simulate _install's backup + push + mv steps for so_patches & qm_patches
                for remote, backup, src_hash, local_patched, patched_hash, mode in (*so_patches, *qm_patches):
                    adb.shell(f"busybox cp -p '{remote}' '{backup}'")
                    staged = f"{remote}.custom-dsp-new"
                    adb.push(local_patched, staged)
                    adb.shell(f"busybox mv '{staged}' '{remote}'")
                self.assertEqual(files[deploy_m2_adb.DEVICE_TX_SO], tx_patched)
                self.assertEqual(files[deploy_m2_adb.DEVICE_TX_SO_REAL], tx_orig)
                self.assertEqual(files[deploy_m2_adb.DEVICE_MW_SO], mw_patched)
                self.assertEqual(files[deploy_m2_adb.DEVICE_MW_SO_REAL], mw_orig)
                for loc in v221.QM_HASHES:
                    self.assertEqual(files[f"{deploy_m2_adb.DEVICE_TRANSLATIONS_DIR}/HgrmMediaPlayerApp_{loc}.qm"], qm_patched[loc])
                    self.assertEqual(files[f"{deploy_m2_adb.DEVICE_TRANSLATIONS_BACKUP}/HgrmMediaPlayerApp_{loc}.qm"], qm_orig[loc])

        # Now run cmd_uninstall and verify all v2.21 backups are restored
        self.assertEqual(deploy_m2_adb.cmd_uninstall(adb), 0)
        self.assertEqual(files[deploy_m2_adb.DEVICE_TX_SO], tx_orig)
        self.assertNotIn(deploy_m2_adb.DEVICE_TX_SO_REAL, files)
        self.assertEqual(files[deploy_m2_adb.DEVICE_MW_SO], mw_orig)
        self.assertNotIn(deploy_m2_adb.DEVICE_MW_SO_REAL, files)
        for loc in v221.QM_HASHES:
            self.assertEqual(files[f"{deploy_m2_adb.DEVICE_TRANSLATIONS_DIR}/HgrmMediaPlayerApp_{loc}.qm"], qm_orig[loc])
            self.assertNotIn(f"{deploy_m2_adb.DEVICE_TRANSLATIONS_BACKUP}/HgrmMediaPlayerApp_{loc}.qm", files)


class TestReleaseLeakScan(unittest.TestCase):
    def assert_scan(self, name, payload, expected):
        with TemporaryDirectory(prefix=".leak-test-", dir=M2_DIR) as scratch:
            root = Path(scratch)
            bundle = root / "bundle"
            bundle.mkdir()
            (bundle / name).write_bytes(payload)
            zip_path = root / "bundle.zip"
            with zipfile.ZipFile(zip_path, "w", zipfile.ZIP_DEFLATED) as archive:
                archive.writestr(f"bundle/{name}", payload)
            tar_path = root / "bundle.tar.gz"
            with tarfile.open(tar_path, "w:gz") as archive:
                member = tarfile.TarInfo(f"bundle/{name}")
                member.size = len(payload)
                archive.addfile(member, io.BytesIO(payload))
            for target in (bundle, zip_path, tar_path):
                with self.subTest(target=target.name, name=name):
                    self.assertEqual(release_leak_scan.main(["--target", str(target)]), expected)

    def test_clean_source_and_dsp_elf_pass(self):
        self.assert_scan("README.md", b"Open source\n", 0)
        self.assert_scan("libCustomDsp.so", b"\x7fELF" + b"\0" * (1048576 + 1), 0)

    def test_only_custom_arm_logwrapper_is_allowlisted(self):
        arm_elf = b"\x7fELF\x01\x01" + b"\0" * 12 + b"\x28\x00"
        self.assert_scan("logwrapper", arm_elf, 0)
        self.assert_scan("logwrapper", b"not an executable", 1)
        self.assert_scan("logwrapper", arm_elf[:-2] + b"\x3e\x00", 1)
        self.assert_scan("logwrapper", arm_elf + b"libglibc_bridge.so", 1)
        self.assert_scan("logwrapper.real", arm_elf, 1)

    def test_known_leaks_fail(self):
        cases = {
            "NW-A40.UPG": b"firmware",
            "HgrmMediaPlayerApp": b"media",
            "unlisted-elf": b"\x7fELF",
            "libCustomDspHook.so": b"\x7fELF" + b"x" * 65532 + b"pst::services",
            "large.txt": b"x" * (1048576 + 1),
            "test_custom_dsp_arm": b"x" * (1048576 + 1),
        }
        for name, payload in cases.items():
            self.assert_scan(name, payload, 1)

    def test_corrupt_zip_and_linked_tar_members_fail(self):
        with TemporaryDirectory(prefix=".leak-test-", dir=M2_DIR) as scratch:
            root = Path(scratch)
            zip_path = root / "bad.zip"
            zip_path.write_bytes(b"PK\x03\x04")
            tar_path = root / "link.tar.gz"
            with tarfile.open(tar_path, "w:gz") as archive:
                member = tarfile.TarInfo("link")
                member.type = tarfile.SYMTYPE
                member.linkname = "stock.UPG"
                archive.addfile(member)
            for target in (zip_path, tar_path):
                self.assertEqual(release_leak_scan.main(["--target", str(target)]), 1)


class TestCustomDspSysopt(unittest.TestCase):
    def setUp(self) -> None:
        self.sh = find_sh()
        self.sandbox = M2_DIR / f"_sysopt_sandbox_{os.getpid()}"
        if self.sandbox.exists():
            shutil.rmtree(self.sandbox)
        (self.sandbox / "tmp").mkdir(parents=True)
        (self.sandbox / "contents").mkdir(parents=True)
        (self.sandbox / "data" / "custom_dsp").mkdir(parents=True)
        (self.sandbox / "proc" / "sys" / "kernel").mkdir(parents=True)
        (self.sandbox / "sys" / "block" / "mmcblk1" / "queue").mkdir(parents=True)
        (self.sandbox / "bin").mkdir(parents=True)

        self.offloaded_irqs = ("184", "186", "187", "188", "193", "202", "212", "72", "163")
        self.kept_irqs = ("103", "104")
        for irq in (*self.offloaded_irqs, *self.kept_irqs):
            p = self.sandbox / "proc" / "irq" / irq
            p.mkdir(parents=True)
            (p / "smp_affinity").write_text("1\n", encoding="utf-8", newline="\n")

        (self.sandbox / "proc" / "sys" / "kernel" / "printk").write_text("7 4 1 7\n", encoding="utf-8", newline="\n")
        for node, init_val in (("scheduler", "cfq"), ("read_ahead_kb", "128"),
                               ("add_random", "1"), ("iostats", "1")):
            (self.sandbox / "sys" / "block" / "mmcblk1" / "queue" / node).write_text(
                f"{init_val}\n", encoding="utf-8", newline="\n"
            )

        for pid, tids in ((101, (101, 102)), (201, (201,)), (202, (202,)),
                          (301, (301,)), (401, (401,)), (501, (501,))):
            for tid in tids:
                (self.sandbox / "proc" / str(pid) / "task" / str(tid)).mkdir(parents=True)

        self.bb_log = self.sandbox / "busybox_calls.log"
        bb = self.sandbox / "bin" / "busybox"
        bb.write_text(
            "#!/bin/sh\n"
            "cmd=\"$1\"; shift\n"
            "case \"$cmd\" in\n"
            "  pidof)\n"
            "    case \"$1\" in\n"
            "      SoundServiceFw) echo 101 ;;\n"
            "      BtTransmitterService) echo 201 ;;\n"
            "      BtCommonService) echo 202 ;;\n"
            "      mtkbt) echo 301 ;;\n"
            "      btif_rxd) echo 401 ;;\n"
            "      exfatfuse) echo 501 ;;\n"
            "    esac\n"
            "    ;;\n"
            "  chrt|renice)\n"
            "    printf '%s %s\\n' \"$cmd\" \"$*\" >> \"$TEST_BB_LOG\"\n"
            "    ;;\n"
            "esac\n",
            encoding="utf-8",
            newline="\n",
        )
        bb.chmod(0o755)

    def tearDown(self) -> None:
        if self.sandbox.exists():
            shutil.rmtree(self.sandbox, ignore_errors=True)

    def _run_sysopt(self, extra_env: dict | None = None) -> subprocess.CompletedProcess:
        env = os.environ.copy()
        rel_sandbox = self.sandbox.relative_to(M2_DIR).as_posix()
        env["CUSTOM_DSP_ROOT"] = rel_sandbox
        env["CUSTOM_DSP_SYSOPT_DELAY"] = "0"
        env["TEST_BB_LOG"] = (self.bb_log.relative_to(M2_DIR)).as_posix()
        env["PATH"] = f"{(self.sandbox / 'bin').resolve()}{os.pathsep}{env.get('PATH', '')}"
        if extra_env:
            env.update(extra_env)
        proc = subprocess.run(
            [self.sh, SYSOPT_SH.name],
            cwd=str(M2_DIR),
            env=env,
            capture_output=True,
            text=True,
            check=False,
        )
        return proc

    def test_lf_line_endings_and_syntax(self) -> None:
        raw = SYSOPT_SH.read_bytes()
        self.assertNotIn(b"\r\n", raw, "custom_dsp_sysopt.sh must use LF line endings")
        proc = subprocess.run([self.sh, "-n", SYSOPT_SH.as_posix()], capture_output=True, text=True)
        self.assertEqual(proc.returncode, 0, proc.stderr)

    def test_applies_sysopt_once_per_boot_and_promotes_rt(self) -> None:
        proc = self._run_sysopt()
        self.assertEqual(proc.returncode, 0, proc.stderr)
        # Wait briefly for the detached background subshell (DELAY=0) to finish.
        for _ in range(40):
            if self.bb_log.is_file() and "renice -5 501" in self.bb_log.read_text(encoding="utf-8"):
                break
            time.sleep(0.05)

        for irq in self.offloaded_irqs:
            val = (self.sandbox / "proc" / "irq" / irq / "smp_affinity").read_text(encoding="utf-8").strip()
            self.assertEqual(val, "2", f"IRQ {irq} not offloaded to CPU1")
        for irq in self.kept_irqs:
            val = (self.sandbox / "proc" / "irq" / irq / "smp_affinity").read_text(encoding="utf-8").strip()
            self.assertEqual(val, "1", f"IRQ {irq} should remain on CPU0")

        self.assertEqual(
            (self.sandbox / "proc" / "sys" / "kernel" / "printk").read_text(encoding="utf-8").strip(),
            "3 4 1 3",
        )
        qdir = self.sandbox / "sys" / "block" / "mmcblk1" / "queue"
        self.assertEqual((qdir / "scheduler").read_text(encoding="utf-8").strip(), "deadline")
        self.assertEqual((qdir / "read_ahead_kb").read_text(encoding="utf-8").strip(), "512")
        self.assertEqual((qdir / "add_random").read_text(encoding="utf-8").strip(), "0")
        self.assertEqual((qdir / "iostats").read_text(encoding="utf-8").strip(), "0")

        calls = self.bb_log.read_text(encoding="utf-8").splitlines()
        for expected in (
            "chrt -f -p 50 101",
            "chrt -f -p 50 102",
            "chrt -f -p 45 201",
            "chrt -f -p 45 202",
            "chrt -f -p 45 301",
            "chrt -f -p 55 401",
            "renice -5 501",
        ):
            self.assertIn(expected, calls)

        # Second invocation in the same boot must be a no-op via lock directory.
        (self.sandbox / "proc" / "sys" / "kernel" / "printk").write_text("9 9 9 9\n", encoding="utf-8", newline="\n")
        self.assertEqual(self._run_sysopt().returncode, 0)
        self.assertEqual(
            (self.sandbox / "proc" / "sys" / "kernel" / "printk").read_text(encoding="utf-8").strip(),
            "9 9 9 9",
        )

    def test_kill_switches_abort_sysopt(self) -> None:
        for kill_path in (
            self.sandbox / "contents" / "custom_dsp_off",
            self.sandbox / "data" / "custom_dsp" / "disabled",
        ):
            with self.subTest(kill_path=kill_path.name):
                kill_path.write_text("1\n", encoding="utf-8")
                self.assertEqual(self._run_sysopt().returncode, 0)
                self.assertFalse((self.sandbox / "tmp" / ".custom_dsp_sysopt_done").exists())
                self.assertEqual(
                    (self.sandbox / "proc" / "sys" / "kernel" / "printk").read_text(encoding="utf-8").strip(),
                    "7 4 1 7",
                )
                kill_path.unlink()


class TestExfatAndSysoptDeploy(unittest.TestCase):
    def test_strip_exfat_single_thread(self) -> None:
        self.assertEqual(
            deploy_m2_adb.strip_exfat_single_thread("-o rw,uid=1000 -s\n"),
            "-o rw,uid=1000\n",
        )
        self.assertEqual(
            deploy_m2_adb.strip_exfat_single_thread("-s -o allow_other\n"),
            "-o allow_other\n",
        )
        self.assertEqual(
            deploy_m2_adb.strip_exfat_single_thread("# keep -s in comment\n-o sync\n"),
            "# keep -s in comment\n-o sync\n",
        )

    def test_install_and_rollback_sysopt_and_exfat_conf(self) -> None:
        exfat_orig = b"-o rw,uid=1000,gid=1000,umask=0000 -s\n"
        exfat_expected = b"-o rw,uid=1000,gid=1000,umask=0000\n"
        files = {
            deploy_m2_adb.DEVICE_EXFAT_CONF: exfat_orig,
        }

        def fake_runner(cmd, **kwargs):
            joined = " ".join(cmd)
            stdout = ""
            if " pull " in joined:
                Path(cmd[-1]).write_bytes(files[cmd[-2]])
            elif " push " in joined:
                files[cmd[-1]] = Path(cmd[-2]).read_bytes()
            elif "then echo present; else echo missing" in joined:
                stdout = "missing\n"
            else:
                for op in ("cp -p", "mv"):
                    m = re.search(rf"busybox {op} '([^']+)' '([^']+)'", joined)
                    if m:
                        src, dst = m.groups()
                        if src in files:
                            files[dst] = files.pop(src) if op == "mv" else files[src]
                        break
                for remote, data in list(files.items()):
                    if f"sha256sum '{remote}'" in joined:
                        stdout = f"{hashlib.sha256(data).hexdigest()}  {remote}\n"
                        break
            return shell_reply(cmd, stdout)

        adb = deploy_m2_adb.AdbClient(runner=fake_runner)
        with TemporaryDirectory(prefix=".m2-exfat-test-", dir=M2_DIR) as scratch:
            patch_info = deploy_m2_adb._prepare_exfatfuse_patch(adb, Path(scratch))
            self.assertIsNotNone(patch_info)
            ex_remote, ex_backup, ex_src_hash, ex_local, ex_patched_hash = patch_info
            self.assertEqual(ex_remote, deploy_m2_adb.DEVICE_EXFAT_CONF)
            self.assertEqual(ex_backup, deploy_m2_adb.DEVICE_EXFAT_CONF_REAL)
            adb.shell(f"busybox cp -p '{ex_remote}' '{ex_backup}'")
            staged = f"{ex_remote}.custom-dsp-new"
            adb.push(ex_local, staged)
            adb.shell(f"busybox mv '{staged}' '{ex_remote}'")
            self.assertEqual(files[deploy_m2_adb.DEVICE_EXFAT_CONF], exfat_expected)
            self.assertEqual(files[deploy_m2_adb.DEVICE_EXFAT_CONF_REAL], exfat_orig)
            # Re-running _prepare_exfatfuse_patch is a no-op once -s is removed.
            self.assertIsNone(deploy_m2_adb._prepare_exfatfuse_patch(adb, Path(scratch)))

        # Rollback restores exfatfuse.conf.real -> exfatfuse.conf
        self.assertEqual(deploy_m2_adb.cmd_uninstall(adb), 0)
        self.assertEqual(files[deploy_m2_adb.DEVICE_EXFAT_CONF], exfat_orig)
        self.assertNotIn(deploy_m2_adb.DEVICE_EXFAT_CONF_REAL, files)


class TestBenchmarkV230Perf(unittest.TestCase):
    def test_cli_help_and_compare(self) -> None:
        proc = subprocess.run([sys.executable, str(BENCHMARK_PY), "--help"], capture_output=True, text=True)
        self.assertEqual(proc.returncode, 0)
        for flag in ("--label", "--out", "--compare"):
            self.assertIn(flag, proc.stdout)

        base = {
            "label": "baseline",
            "processes": {
                "SoundServiceFw": {"running": True, "policy": "SCHED_OTHER", "rtprio": 0, "nice": -15,
                                   "nonvoluntary_ctxt_switches": 1000, "vm_rss_kb": 12000},
            },
            "interrupts": {"offloaded": {"cpu0": 5000, "cpu1": 0}, "audio_bt": {"cpu0": 200, "cpu1": 0}},
            "sysfs": {"printk": "7 4 1 7", "mmcblk1_scheduler": "cfq", "mmcblk1_read_ahead_kb": "128",
                      "mmcblk1_add_random": "1", "mmcblk1_iostats": "1", "exfatfuse_single_thread_flag": True},
            "throughput_mb_s": {"emmc_32m": 40.0, "microsd_32m": 18.0},
        }
        opt = {
            "label": "optimized",
            "processes": {
                "SoundServiceFw": {"running": True, "policy": "SCHED_FIFO", "rtprio": 50, "nice": -15,
                                   "nonvoluntary_ctxt_switches": 120, "vm_rss_kb": 12000},
            },
            "interrupts": {"offloaded": {"cpu0": 5000, "cpu1": 4500}, "audio_bt": {"cpu0": 400, "cpu1": 0}},
            "sysfs": {"printk": "3 4 1 3", "mmcblk1_scheduler": "deadline", "mmcblk1_read_ahead_kb": "512",
                      "mmcblk1_add_random": "0", "mmcblk1_iostats": "0", "exfatfuse_single_thread_flag": False},
            "throughput_mb_s": {"emmc_32m": 42.0, "microsd_32m": 24.0},
        }
        with TemporaryDirectory(prefix=".bench-test-", dir=M2_DIR) as scratch:
            bp = Path(scratch) / "base.json"
            op = Path(scratch) / "opt.json"
            bp.write_text(json.dumps(base), encoding="utf-8")
            op.write_text(json.dumps(opt), encoding="utf-8")
            cmp_proc = subprocess.run(
                [sys.executable, str(BENCHMARK_PY), "--compare", str(bp), str(op)],
                capture_output=True, text=True,
            )
            self.assertEqual(cmp_proc.returncode, 0, cmp_proc.stderr)
            self.assertIn("SCHED_FIFO/50/-15", cmp_proc.stdout)
            self.assertIn("+6.00 MB/s (+33.3%)", cmp_proc.stdout)

    def test_parsers(self) -> None:
        # 41+ fields in /proc/<pid>/stat
        stat = "101 (SoundServiceFw) S " + " ".join(["0"] * 15) + " -15 " + " ".join(["0"] * 20) + " 50 1"
        parsed = benchmark_v230_perf.parse_proc_stat(stat)
        self.assertEqual(parsed, {"policy": "SCHED_FIFO", "rtprio": 50, "nice": -15})

        irq_text = (
            "           CPU0       CPU1\n"
            "103:        400          0       GIC  mtk-btif\n"
            "184:       5000       4500       GIC  disp_ovl\n"
        )
        irqs = benchmark_v230_perf.parse_interrupts(irq_text)
        self.assertEqual(irqs["offloaded"], {"cpu0": 5000, "cpu1": 4500})
        self.assertEqual(irqs["audio_bt"], {"cpu0": 400, "cpu1": 0})
        self.assertEqual(
            benchmark_v230_perf.parse_dd_throughput("33554432 bytes (32.0MB) copied, 1.000 seconds, 32.0MB/s"),
            32.0,
        )


class TestMilestone3UiAndConfig(unittest.TestCase):
    def test_qml_panel_exposes_m3_controls(self) -> None:
        qml = (M2_DIR / "ui" / "CustomDspPanel.qml").read_text(encoding="utf-8")
        for token in (
            'key: "tuning"', "wm1a", "wm1z", "dmpz1",
            'key: "resampler"', "soxr_hq", "soxr_vhq",
            'key: "resampler_phase"', "min_phase",
        ):
            self.assertIn(token, qml)

    def test_default_ini_contains_m3_defaults(self) -> None:
        ini = DEFAULT_INI.read_text(encoding="utf-8")
        self.assertRegex(ini, r"(?m)^tuning=off$")
        self.assertRegex(ini, r"(?m)^resampler=neon$")
        self.assertRegex(ini, r"(?m)^resampler_phase=linear$")

    def test_deploy_pushes_and_removes_liboggopusvfs(self) -> None:
        with TemporaryDirectory(prefix=".vfs-deploy-", dir=M2_DIR) as scratch:
            vfs_dir = Path(scratch)
            vfs_so = vfs_dir / "libOggOpusVfs.so"
            vfs_so.write_bytes(b"\x7fELF_VFS_TEST")
            with patch.object(deploy_m2_adb, "OGG_OPUS_VFS_DIR", vfs_dir):
                adb = Mock(spec=deploy_m2_adb.AdbClient)
                hashes = {
                    deploy_m2_adb.DEVICE_CORE_SO: deploy_m2_adb.sha256_file(CUSTOM_DSP_DIR / "libCustomDsp.so"),
                    deploy_m2_adb.DEVICE_HOOK_SO: deploy_m2_adb.sha256_file(CUSTOM_DSP_DIR / "libCustomDspHook.so"),
                    deploy_m2_adb.DEVICE_VFS_SO: deploy_m2_adb.sha256_file(vfs_so),
                    deploy_m2_adb.DEVICE_HAGODAEMON: deploy_m2_adb.sha256_file(WRAPPER_SH),
                    deploy_m2_adb.DEVICE_SYSOPT: deploy_m2_adb.sha256_file(SYSOPT_SH),
                }
                for name in deploy_m2_adb.UI_FILES:
                    hashes[f"{deploy_m2_adb.DEVICE_UI_DIR}/{name}"] = deploy_m2_adb.sha256_file(M2_DIR / "ui" / name)
                player_bytes = b"patched-player"
                hashes[deploy_m2_adb.DEVICE_PLAYER] = hashlib.sha256(player_bytes).hexdigest()
                hashes[deploy_m2_adb.DEVICE_PLAYER_REAL] = hashlib.sha256(b"orig-player").hexdigest()
                prop_bytes = b"ro.sony.version=2.20\nro.sony.swid=03.01.E.2.20.00\n"
                prop_hash = hashlib.sha256(prop_bytes).hexdigest()
                hashes[deploy_m2_adb.DEVICE_VERSION] = prop_hash
                hashes[deploy_m2_adb.DEVICE_VERSION_REAL] = prop_hash

                adb.remote_sha256.side_effect = lambda remote: (
                    prop_hash if remote.startswith(deploy_m2_adb.DEVICE_VERSION_REAL)
                    else hashes[deploy_m2_adb.DEVICE_PLAYER] if remote == f"{deploy_m2_adb.DEVICE_PLAYER}.custom-dsp-new"
                    else hashes.get(remote)
                )
                adb.shell.side_effect = lambda script, check=True: (
                    "yes" if "if [ -d /contents ]" in script else
                    "missing" if "echo exists" in script else
                    "missing" if "then echo present; else echo missing" in script else
                    "600 0 0" if "stat -c '%a %u %g'" in script else
                    ""
                )
                with patch.object(deploy_m2_adb, "_prepare_exfatfuse_patch", return_value=None):
                    player_file = vfs_dir / "patched-player"
                    player_file.write_bytes(player_bytes)
                    prop_file = vfs_dir / "build.prop"
                    prop_file.write_bytes(prop_bytes)
                    rc = deploy_m2_adb._install(
                        adb, player_file, hashes[deploy_m2_adb.DEVICE_PLAYER_REAL],
                        False, prop_file, "2.60", prop_hash, "600 0 0",
                    )
                    self.assertEqual(rc, 0)

                adb.push.assert_any_call(vfs_so, deploy_m2_adb.DEVICE_VFS_SO)
                shell_cmds = [c.args[0] for c in adb.shell.call_args_list]
                self.assertTrue(any(deploy_m2_adb.DEVICE_BOOTCOUNT_MEDIAPLAYER in c for c in shell_cmds))
                self.assertTrue(any(deploy_m2_adb.DEVICE_DISABLED_MEDIAPLAYER in c for c in shell_cmds))

                adb.shell.reset_mock()
                hashes[deploy_m2_adb.DEVICE_PLAYER] = hashes[deploy_m2_adb.DEVICE_PLAYER_REAL]
                deploy_m2_adb.cmd_uninstall(adb)
                rm_cmds = [c.args[0] for c in adb.shell.call_args_list]
                self.assertTrue(any(
                    deploy_m2_adb.DEVICE_VFS_SO in c
                    and deploy_m2_adb.DEVICE_BOOTCOUNT_MEDIAPLAYER in c
                    and deploy_m2_adb.DEVICE_DISABLED_MEDIAPLAYER in c
                    for c in rm_cmds
                ))

    def test_qml_panel_signal_path_view_and_qt56_syntax(self) -> None:
        qml = (M2_DIR / "ui" / "CustomDspPanel.qml").read_text(encoding="utf-8")
        for token in (
            "showingChain",
            "Signal Path",
            "file:///tmp/custom_dsp_chain.json",
            "file:///tmp/custom_dsp_chain_bt.json",
            "Idle (Config Preview)",
            "1 · OUTPUT & FORMAT",
            "2 · SYSTEM DSP (SONY)",
            "3 · RESAMPLER (SRC)",
            "4 · PEQ / AUTOEQ",
            "5 · SOUND SIGNATURE",
            "6 · SPATIAL & GAIN",
            "7 · PROTECTION",
            "sys_direct_source",
            "sys_clearaudio",
            "sys_eq_enabled",
            "sys_eq10_db",
            "10-Band EQ (dB, Wired+BT)",
            "src !== null && src.sample_rate >= 88200",
            "!bt.sys_seen && wired && wired.sys_seen ? wired : chosen",
            "sys_dsee",
            "sys_dc_phase",
            "sys_dyn_norm",
            "sys_vinyl",
            "sys_vpt",
            "50 ms Crossfade",
        ):
            self.assertIn(token, qml)
        self.assertNotIn("=>", qml)
        self.assertNotRegex(qml, r"\b(const|let)\s+")
        self.assertNotIn("?.", qml)

    def test_ui_fluid_motion_and_atlas_tuning(self) -> None:
        panel = (M2_DIR / "ui" / "CustomDspPanel.qml").read_text(encoding="utf-8")
        cfg = (M2_DIR / "ui" / "DspConfig.qml").read_text(encoding="utf-8")
        btn = (M2_DIR / "ui" / "DspButton.qml").read_text(encoding="utf-8")
        wrapper = WRAPPER_SH.read_text(encoding="utf-8")
        sysopt = SYSOPT_SH.read_text(encoding="utf-8")

        for token in (
            "Easing.OutQuint",
            "Easing.OutQuart",
            "Easing.OutCubic",
            "Flickable.DragAndOvershootBounds",
            "maximumFlickVelocity: 6500",
            "id: presetsLoader",
            "id: chainLoader",
            "id: sheet",
        ):
            self.assertIn(token, panel)
        self.assertIn("property int pollInterval:", cfg)
        self.assertIn("cachedMap", cfg)
        self.assertIn("Easing.OutBack", btn)
        self.assertIn("QSG_ATLAS_WIDTH=2048", wrapper)
        self.assertIn("tune_cpufreq_ui", sysopt)
        self.assertIn("renice_ui", sysopt)
        self.assertIn("unlock_uac2_384k", sysopt)
        self.assertIn("/sys/module/icx_pm_helper/parameters/icx_bid2", sysopt)
        self.assertIn("UsbDeviceAudioPlayerService", wrapper)
        self.assertIn("bootcount_usbdac", wrapper)
        self.assertIn("promote_rt UsbHostConnectionService 52", sysopt)

    def test_usb_dac_low_latency_patch_stock_v2_and_idempotent(self) -> None:
        import struct

        for orig_prefill in (500, 100):
            buf = bytearray(0x34000)
            struct.pack_into("<I", buf, deploy_m2_adb.USB_DAC_PREFILL_OFF, orig_prefill)
            buf[deploy_m2_adb.USB_DAC_CEILING_DIV_OFF:deploy_m2_adb.USB_DAC_CEILING_DIV_OFF + 8] = (
                deploy_m2_adb.USB_DAC_CEILING_DIV_ORIG
            )
            struct.pack_into("<I", buf, deploy_m2_adb.USB_DAC_WAIT_AVAIL_OFF, deploy_m2_adb.USB_DAC_WAIT_AVAIL_ORIG)
            struct.pack_into("<I", buf, deploy_m2_adb.USB_DAC_F_START_OFF, deploy_m2_adb.USB_DAC_F_START_ORIG)
            buf[deploy_m2_adb.USB_DAC_PCM_WAIT_OFF:deploy_m2_adb.USB_DAC_PCM_WAIT_OFF + 2] = (
                deploy_m2_adb.USB_DAC_PCM_WAIT_ORIG
            )
            for off, old, _new in deploy_m2_adb.USB_DAC_WRITE_SLEEP_PATCHES:
                buf[off:off + len(old)] = old
            patched = deploy_m2_adb.patch_usb_dac_low_latency(bytes(buf))
            self.assertEqual(
                struct.unpack_from("<I", patched, deploy_m2_adb.USB_DAC_PREFILL_OFF)[0],
                deploy_m2_adb.USB_DAC_PREFILL_TARGET_MS,
            )
            self.assertEqual(
                patched[deploy_m2_adb.USB_DAC_CEILING_DIV_OFF:deploy_m2_adb.USB_DAC_CEILING_DIV_OFF + 8],
                deploy_m2_adb.USB_DAC_CEILING_DIV_NEW,
            )
            self.assertEqual(
                struct.unpack_from("<I", patched, deploy_m2_adb.USB_DAC_WAIT_AVAIL_OFF)[0],
                deploy_m2_adb.USB_DAC_WAIT_AVAIL_NEW,
            )
            self.assertEqual(
                struct.unpack_from("<I", patched, deploy_m2_adb.USB_DAC_F_START_OFF)[0],
                deploy_m2_adb.USB_DAC_F_START_NEW,
            )
            self.assertEqual(
                patched[deploy_m2_adb.USB_DAC_PCM_WAIT_OFF:deploy_m2_adb.USB_DAC_PCM_WAIT_OFF + 2],
                deploy_m2_adb.USB_DAC_PCM_WAIT_NEW,
            )
            for off, _old, new in deploy_m2_adb.USB_DAC_WRITE_SLEEP_PATCHES:
                self.assertEqual(patched[off:off + len(new)], new)
            self.assertEqual(deploy_m2_adb.patch_usb_dac_low_latency(patched), patched)

        unrelated = bytearray(0x34000)
        self.assertEqual(deploy_m2_adb.patch_usb_dac_low_latency(bytes(unrelated)), bytes(unrelated))

    def test_sound_service_192k_restore_is_idempotent(self) -> None:
        buf = bytearray(0x018000)
        for off, _old, new in deploy_m2_adb.SOUND_SERVICE_384K_PATCHES:
            buf[off] = new
        restored = deploy_m2_adb.restore_sound_service_192k(bytes(buf))
        for off, old, _new in deploy_m2_adb.SOUND_SERVICE_384K_PATCHES:
            self.assertEqual(restored[off], old)
        self.assertEqual(deploy_m2_adb.restore_sound_service_192k(restored), restored)
        unrelated = bytearray(0x018000)
        unrelated[0x01745E] = 0xFF
        self.assertEqual(deploy_m2_adb.restore_sound_service_192k(bytes(unrelated)), bytes(unrelated))

    def test_oneclick_installer_version_and_cli_dispatch(self) -> None:
        import io
        import contextlib
        import oneclick_installer

        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            rc = oneclick_installer.main(["--version"])
        self.assertEqual(rc, 0)
        self.assertEqual(buf.getvalue().strip(), (M2_DIR / "VERSION").read_text(encoding="ascii").strip())
        self.assertTrue((M2_DIR / "launchers" / "install.sh").is_file())
        self.assertNotIn(b"\r\n", (M2_DIR / "launchers" / "install.sh").read_bytes())

    def test_nw_upg_adb_roundtrip(self) -> None:
        import nw_upg_adb

        script = M2_DIR.parent / "enable_adb_update.sh"
        upg = nw_upg_adb.build_adb_upg(script)
        entries = nw_upg_adb.unpack_upg_bytes(upg)
        self.assertEqual(len(entries), 2)
        self.assertEqual(len(entries[0]), 4096)
        self.assertTrue(entries[0].startswith(b"#!/bin/sh\n"))
        self.assertIn(b"persist.sys.sony.icx.adb", entries[0])


if __name__ == "__main__":
    unittest.main()
