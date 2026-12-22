# Milestone 2 (v2.30) On-Device Integration — Sony NW-A40 (MrWalkman A50-Port)

This directory contains the on-device deployment, boot-guard wrapper, and configuration template for the native ARMv7-hf NEON DSP engine (`libCustomDsp.so` + `libCustomDspHook.so`).

## Architecture

- **Per-service `LD_PRELOAD` wrapper (`hagodaemon_dsp_wrapper.sh`)**: Replaces `/system/vendor/sony/bin/hagodaemon` (backing up the original binary to `hagodaemon.real`). Only `SoundServiceFw` (started by `init.hagoromo.rc` as `hagoromo11`) receives `LD_PRELOAD=/system/vendor/sony/lib/libCustomDspHook.so` and `CUSTOM_DSP_CONFIG`. `HgrmMediaPlayerApp`, `adbd`, and all other daemons run untouched.
- **Atomic boot-guard**: Before launching `SoundServiceFw`, `/data/custom_dsp/bootcount` is atomically incremented. If `SoundServiceFw` stays alive past 10 seconds, `bootcount` is reset to `0`. After 3 consecutive early crashes, `/data/custom_dsp/disabled` is created automatically and `hagodaemon.real` launches without `LD_PRELOAD`.

## Files

| File | Purpose |
| --- | --- |
| `hagodaemon_dsp_wrapper.sh` | POSIX `/system/bin/sh` wrapper with service filter, kill-switch, and boot-guard |
| `custom_dsp.ini` | Safe flat/bypass-ready default configuration template |
| `deploy_m2_adb.py` | ADB deployment, ARM test runner, status probe, and rollback tool |
| `test_m2_integration.py` | Unit & integration test suite |

## Quick Start

1. **Run on-device ARM unit tests** (non-destructive, runs in `/tmp` and cleans up):
   ```powershell
   python tools\firmware_analysis\m2_integration\deploy_m2_adb.py --test-arm
   ```

2. **Install to device** (remounts `/system` rw, backs up `hagodaemon.real` once, verifies SHA-256, remounts ro):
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

## Configuration & Hotkeys

- Edit `/contents/WALKMAN/DSP/custom_dsp.ini` (or `/data/custom_dsp/custom_dsp.ini`). Changes are hot-reloaded within **250 ms** with a **50 ms** crossfade on bypass transitions.
- **Hardware Bypass Hotkey**: Start with HOLD off and slide the switch **ON → OFF → ON → OFF** within **1.5 seconds**. The final OFF toggles DSP bypass once and leaves the player unlocked. No volume buttons are involved.

## Emergency Disable & Rollback

- **Quick disable (no ADB needed)**: Create an empty file `/contents/custom_dsp_off` (via USB mass storage) and reboot.
- **Full ADB rollback**:
  ```powershell
  python tools\firmware_analysis\m2_integration\deploy_m2_adb.py --rollback
  ```
