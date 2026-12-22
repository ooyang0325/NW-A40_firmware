#!/usr/bin/env python3
"""Unit and integration tests for Milestone 2 on-device integration."""

from __future__ import annotations

import os
import hashlib
import shutil
import struct
import subprocess
import sys
import unittest
import zlib
from pathlib import Path
from typing import List
from unittest.mock import patch

M2_DIR = Path(__file__).resolve().parent
REPO_ROOT = M2_DIR.parents[2]
CUSTOM_DSP_DIR = REPO_ROOT / "tools" / "custom_dsp"
WRAPPER_SH = M2_DIR / "hagodaemon_dsp_wrapper.sh"
DEFAULT_INI = M2_DIR / "custom_dsp.ini"
DEPLOY_PY = M2_DIR / "deploy_m2_adb.py"

sys.path.insert(0, str(M2_DIR))
import deploy_m2_adb  # noqa: E402
import patch_m2_dsp_ui as ui_patcher  # noqa: E402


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
            ["BtCommonService", "BtTransmitterService", "sub_sm"],
            ["HgrmMediaPlayerApp"],
        ):
            res = self._run_wrapper(argv)
            self.assertEqual(res["LD_PRELOAD"], "")
            self.assertEqual(res["CUSTOM_DSP_CONFIG"], "")
            self.assertEqual(res["ARGS"], " ".join(argv))
            self.assertFalse((self.sandbox / "data" / "custom_dsp" / "bootcount").exists())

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
            (30, True, "SoundEnhancementSetting.qml", b"Column { id: soundEnhancementSettingItems }\n"),
            (1200, False, "PlayerWindow.qml", b"Item {\nid: header\n}\n"),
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
        with patch.object(ui_patcher, "SLOTS", slots):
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


class TestDeployM2Adb(unittest.TestCase):
    def test_cli_help(self) -> None:
        proc = subprocess.run([sys.executable, str(DEPLOY_PY), "--help"], capture_output=True, text=True)
        self.assertEqual(proc.returncode, 0)
        for flag in ("--install", "--uninstall", "--rollback", "--status", "--test-arm", "--force-config"):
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
            rc = 1 if "LD_LIBRARY_PATH=/tmp /tmp/test_custom_dsp_arm" in joined else 0
            return subprocess.CompletedProcess(cmd, rc, stdout="fail\n" if rc else "", stderr="")

        adb = deploy_m2_adb.AdbClient(runner=fake_runner)
        rc = deploy_m2_adb.cmd_test_arm(adb)
        self.assertEqual(rc, 1)
        self.assertTrue(any("busybox rm -rf /tmp/tests '/tmp/test_custom_dsp_arm'" in " ".join(c) for c in calls))

    def run_install(self, existing=(), force_config=False, has_contents=True, reinstall=False) -> List[str]:
        expected_hashes = {
            deploy_m2_adb.DEVICE_CORE_SO: deploy_m2_adb.sha256_file(CUSTOM_DSP_DIR / "libCustomDsp.so"),
            deploy_m2_adb.DEVICE_HOOK_SO: deploy_m2_adb.sha256_file(CUSTOM_DSP_DIR / "libCustomDspHook.so"),
            deploy_m2_adb.DEVICE_HAGODAEMON: deploy_m2_adb.sha256_file(WRAPPER_SH),
        }
        original, patched = b"original-player", b"patched-player"
        original_hash = hashlib.sha256(original).hexdigest()
        player = deploy_m2_adb.DEVICE_PLAYER
        backup = deploy_m2_adb.DEVICE_PLAYER_REAL
        expected_hashes[player] = original_hash
        if reinstall:
            expected_hashes[backup] = original_hash
            expected_hashes[player] = hashlib.sha256(patched).hexdigest()
        calls: List[str] = []

        def fake_runner(cmd, capture_output=True, text=True, check=False):
            joined = " ".join(cmd)
            calls.append(joined)
            stdout = ""
            if " pull " in joined:
                self.assertEqual(cmd[-2], backup if reinstall else player)
                Path(cmd[-1]).write_bytes(original)
            if " push " in joined and (
                    cmd[-1].startswith(deploy_m2_adb.DEVICE_UI_DIR + "/") or
                    cmd[-1].endswith(".custom-dsp-new")):
                expected_hashes[cmd[-1]] = deploy_m2_adb.sha256_file(Path(cmd[-2]))
            if f"cp -p '{player}' '{backup}'" in joined:
                expected_hashes[backup] = expected_hashes[player]
            if f"mv '{player}.custom-dsp-new' '{player}'" in joined:
                expected_hashes[player] = expected_hashes[f"{player}.custom-dsp-new"]
            if "echo exists" in joined:
                stdout = "exists\n" if any(f"'{p}'" in joined for p in existing) else "missing\n"
            if "if [ -d /contents ]; then echo yes; fi" in joined and has_contents:
                stdout = "yes\n"
            for remote, digest in expected_hashes.items():
                if f"sha256sum '{remote}'" in joined:
                    stdout = f"{digest}  {remote}\n"
                    break
            return subprocess.CompletedProcess(cmd, 0, stdout=stdout, stderr="")

        adb = deploy_m2_adb.AdbClient(runner=fake_runner)
        with patch.object(deploy_m2_adb, "patch_player", return_value=patched) as patcher:
            rc = deploy_m2_adb.cmd_install(adb, force_config=force_config)
            patcher.assert_called_once_with(original)
        self.assertEqual(rc, 0)
        return calls

    def test_install_verifies_sha_and_remounts_ro(self) -> None:
        calls = self.run_install()
        self.assertTrue(any("mount -o remount,rw /system" in c for c in calls))
        self.assertTrue(any("mount -o remount,ro /system" in c for c in calls))
        self.assertTrue(any("if [ ! -e '/system/vendor/sony/bin/hagodaemon.real' ]" in c for c in calls))
        self.assertTrue(any("cp -p" in c and deploy_m2_adb.DEVICE_PLAYER_REAL in c for c in calls))
        for name in deploy_m2_adb.UI_FILES:
            self.assertTrue(any(" push " in c and c.endswith(f"{deploy_m2_adb.DEVICE_UI_DIR}/{name}") for c in calls))
        self.assertTrue(any(f"chmod 0660 '{deploy_m2_adb.DEVICE_DATA_INI}'" in c for c in calls))
        for path in (deploy_m2_adb.DEVICE_DATA_INI, deploy_m2_adb.DEVICE_CONTENTS_INI):
            self.assertTrue(any(" push " in c and c.endswith(path) for c in calls))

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
            return subprocess.CompletedProcess(cmd, 0, stdout=stdout, stderr="")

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


if __name__ == "__main__":
    unittest.main()
