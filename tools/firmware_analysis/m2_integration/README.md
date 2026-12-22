# Milestone 2 (v2.30) On-Device Integration — Sony NW-A40 (MrWalkman A50-Port)

This directory integrates the native ARMv7-hf DSP engine with the Walkman player. Open **Sound Settings → Custom DSP** for the full control panel, or tap **DSP / BYP** in Now Playing for quick A/B comparison.

## Architecture

- **Per-service wrapper:** Only `SoundServiceFw` receives the DSP `LD_PRELOAD`. The `appmgrservice` parent starts `HgrmMediaPlayerApp` without preload and exports the local QML XHR flags for compatibility. Sony's Qt 5.3.2 library predates those flags; upstream Qt 5.3.2 implements local GET/PUT without them.
- **Player patch:** Fixed Qt RCC edits load the external QML assets from Sound Settings and the normal/Simple Mode player shells. The patcher fingerprints the original resources, verifies zlib integrity, and does not change ELF size or offsets. Sony binaries are pulled locally at installation; none are part of the source distribution.
- **Atomic boot-guard**: Before launching `SoundServiceFw`, `/data/custom_dsp/bootcount` is atomically incremented. If `SoundServiceFw` stays alive past 10 seconds, `bootcount` is reset to `0`. After 3 consecutive early crashes, `/data/custom_dsp/disabled` is created automatically and `hagodaemon.real` launches without `LD_PRELOAD`.

## Files

| File | Purpose |
| --- | --- |
| `hagodaemon_dsp_wrapper.sh` | POSIX `/system/bin/sh` wrapper with service filter, kill-switch, and boot-guard |
| `custom_dsp.ini` | Safe flat/bypass-ready default configuration template |
| `deploy_m2_adb.py` | ADB deployment, ARM test runner, status probe, and rollback tool |
| `patch_m2_dsp_ui.py` | Offline fixed-slot RCC patcher |
| `ui/*.qml` | Touch controls, launcher row, Now Playing toggle, and XHR settings I/O |
| `test_m2_integration.py` | Unit & integration test suite |

## Quick Start

1. **Run on-device ARM unit tests** (non-destructive, runs in `/tmp` and cleans up):
   ```powershell
   python tools\firmware_analysis\m2_integration\deploy_m2_adb.py --test-arm
   ```

2. **Install to device** (backs up `hagodaemon` and `HgrmMediaPlayerApp` once, verifies installed hashes, remounts `/system` ro):
   ```powershell
   python tools\firmware_analysis\m2_integration\deploy_m2_adb.py --install
   ```
   Reboot the Walkman after installation. Existing DSP INIs are preserved;
   add `--force-config` to explicitly replace them with defaults.

3. **Verify live status & `/proc/<pid>/maps`**:
   ```powershell
   python tools\firmware_analysis\m2_integration\deploy_m2_adb.py --status
   ```
   Confirm both `libCustomDspHook.so` and `libCustomDsp.so` show `LOADED`.
   The same command reports the player patch and each installed QML asset.

## Configuration & Hotkeys

- The engine reads the media INI when available, otherwise `/data/custom_dsp/custom_dsp.ini`. The panel updates the active file and mirrors the changed setting to the data fallback when available, without replacing either file's inline filters. Both Sony processes use UID/GID 100; the data INI is group-writable, while the parent directory stays root-owned and non-writable so neither process can replace boot-guard files.
- Copy AutoEQ `.txt` files to `WALKMAN/DSP` or `/data/custom_dsp`. Choose one in the panel or set `preset=filename.txt` in the INI. **Inline INI** (`preset=none`) restores the built-in lines. The list refreshes about every two seconds.
- INI changes hot-reload within **250 ms**; bypass transitions crossfade over **50 ms**. The HOLD monitor is **off by default**. Setting `CUSTOM_DSP_HOTKEY=1` in SoundServiceFw's launch environment explicitly re-enables it.

## Emergency Disable & Rollback

- **Quick disable (no ADB needed)**: Create an empty file `/contents/custom_dsp_off` (via USB mass storage) and reboot.
- **Full ADB rollback**:
  ```powershell
  python tools\firmware_analysis\m2_integration\deploy_m2_adb.py --rollback
  ```
  This restores both original binaries, deletes the installed QML assets, and preserves both DSP INIs and your presets.
