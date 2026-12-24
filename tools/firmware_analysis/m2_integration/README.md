# Milestone 2 (v2.31) On-Device Integration — Sony NW-A40 (MrWalkman A50-Port)

This directory integrates the native ARMv7-hf DSP engine with the Walkman player. Open **Settings → Sound → Sound Settings → Custom DSP**, or swipe up from **Now Playing** and tap **Custom DSP** in the Sound Adjustment header. Tap **DSP / BYP** in Now Playing to compare active and bypassed playback.

## Architecture

- **Per-service wrapper:** `SoundServiceFw`, `BtTransmitterService`, `FuncMgrServiceFw`, and `MediaStoreService`/`PlayerService` receive isolated per-service `LD_PRELOAD` hooks with independent 3-strike boot-guards. The `appmgrservice` parent starts `HgrmMediaPlayerApp` without preload, exports local QML XHR flags, and expands the Mali-400 Qt SceneGraph texture atlas (`QSG_ATLAS_WIDTH=2048`, `QSG_ATLAS_HEIGHT=2048`, `QSG_ATLAS_SIZE_LIMIT=1024`) to reduce draw-call batch breaks.
- **UI responsiveness & Apple HIG motion (`v2.62`):** `custom_dsp_sysopt.sh` promotes `HgrmMediaPlayer` and `QSGRenderThread` to `nice -12` (below `SCHED_FIFO` audio/BT threads, above background I/O) and tunes MT8590 `cpufreq/hotplug` (`up_threshold=40`, `cpu_up_threshold=50`, `sampling_down_factor=6`) for faster touch/scroll boost. `DspConfig.qml` caches parsed INI keys in O(1) (`cachedMap`) and lowers background XHR polling to 2500 ms. `CustomDspPanel.qml` lazy-loads `presets` and `Signal Path` via `Loader`, uses `DragAndOvershootBounds` rubber-band scroll physics (`maximumFlickVelocity: 6500`), and applies GPU-composited slide/parallax transitions and spring micro-interactions.
- **Bluetooth scheduling:** The `BtTransmitterService` launch wrapper makes one background attempt to give running `mtkbt` processes `SCHED_FIFO` priority 45. An absent process or permissions failure does not delay service launch.
- **Player patch:** The DSP badge loads inside the active normal/Simple Mode Now Playing pages, not their shared player shells. The detailed audio settings list has one native-height row; the outer Sound settings list is unchanged. The effect screens share a 90-pixel header with a 54-pixel shortcut centered above the two-pixel divider. Both entries open the same full-screen panel. The patcher fingerprints the original resources, verifies zlib integrity, and does not change ELF size or offsets. Sony binaries are pulled locally at installation; none are part of the source distribution.
- **Bluetooth Information:** While visible, the page reads the transmitter's `/tmp/v221_bt_info.json` asynchronously every 1.5 seconds, retaining Sony's information rows. It displays the negotiated codec when known and falls back to native playback status when no snapshot is available. The file reports source PCM rate and channel count, not the over-the-air LDAC bitrate; no Sony SDK or QML plugin is needed.
- **v2.21 LDAC HQ & Translations:** `--install` restores the stock LDAC quality table (`0` = HQ 990 kbps) in `libBtTransmitterService.so` and `libBtMw.so` when v2.20's forced 660 kbps bytes are present (backing up modified `.so` files to `.real`), and patches the 13 `HgrmMediaPlayerApp_*.qm` translation files (backed up under `/system/vendor/sony/translations/.m2_backup/`) to display `LDAC HQ (990kbps)` / `LDAC HQ 990` / `LDAC HQ`. `--rollback` restores all backups cleanly.
- **Atomic boot-guard**: Before launching `SoundServiceFw`, `/data/custom_dsp/bootcount` is atomically incremented. If `SoundServiceFw` stays alive past 10 seconds, `bootcount` is reset to `0`. After 3 consecutive early crashes, `/data/custom_dsp/disabled` is created automatically and `hagodaemon.real` launches without `LD_PRELOAD`.

The badge and artwork bounds below use `(x, y, width, height)` in **Now Playing content coordinates**. With the standard 28-pixel status bar, add 28 to `y` for screen coordinates. The stock transport row is at `y=618–727` when shown; the navigation bar is at `y=728–799`.

| Now Playing mode | DSP/BYP touch bounds | Artwork bounds |
| --- | --- | --- |
| Normal | `(0, 0, 40, 44)` | `(40, 8, 400, 400)` |
| Simple | `(0, 0, 48, 28)` | `(0, 28, 480, 480)` |
| Simple with USB/BT audio output | `(0, 92, 40, 44)` | `(40, 92, 400, 400)` |

## Files

| File | Purpose |
| --- | --- |
| `hagodaemon_dsp_wrapper.sh` | POSIX `/system/bin/sh` wrapper with service filter, kill-switch, and boot-guard |
| `custom_dsp.ini` | Safe flat/bypass-ready default configuration template |
| `deploy_m2_adb.py` | ADB deployment, ARM test runner, status probe, and rollback tool |
| `VERSION` | Default Sony-format version stamp (`2.62`) |
| `patch_m2_dsp_ui.py` | Offline fixed-slot RCC patcher |
| `launchers/*.bat` | Windows install, rollback, and status launchers |
| `release_leak_scan.py` | Release policy scanner for a staging directory, ZIP, or `.tar.gz` |
| `ui/*.qml` | Touch controls, launcher row, Now Playing toggle, and XHR settings I/O |
| `test_m2_integration.py` | Unit & integration test suite |

## Quick Start

Extract the entire release archive. Install Python 3 and [ADB platform-tools](https://developer.android.com/tools/releases/platform-tools) separately; the archives do not include ADB or Sony firmware. For a Windows checkout, the tool also checks the repository's `tools\platform-tools\adb.exe`. On Windows, double-click `install_custom_dsp.bat`, `status_custom_dsp.bat`, or `rollback_custom_dsp.bat` in `tools\firmware_analysis\m2_integration\launchers`. On Linux or macOS, run the same Python CLI with `python3`, using `/` in local paths.

1. **Run on-device ARM unit tests** (non-destructive, runs in `/tmp` and cleans up):
   ```powershell
   python tools\firmware_analysis\m2_integration\deploy_m2_adb.py --test-arm
   ```

2. **Install to device** (backs up `hagodaemon`, `HgrmMediaPlayerApp`, and `build.prop`, verifies installed hashes, and remounts `/system` read-only):
   ```powershell
   python tools\firmware_analysis\m2_integration\deploy_m2_adb.py --install
   ```
   Reboot the Walkman after installation. Existing DSP INIs are preserved;
   add `--force-config` to explicitly replace them with defaults.
   If the running player keeps `/system` busy after a verified install, the
   installer syncs writes and succeeds with a note to reboot for a clean
   read-only remount.
   Installation first checks for ARMv7, Linux 3.10.x, both native Sony binaries,
   at least 4096 KiB free on `/system` and 2048 KiB on `/data`, and a passing
   `LD_BIND_NOW=1` test with the new DSP libraries in `/tmp`. No `/system` writes
   occur unless those gates pass or you explicitly use `--skip-preflight`.

   When `tools/logwrapper/logwrapper` is present, the installer also smoke-tests
   it in `/tmp` with `LD_BIND_NOW=1`, verifies SHA-256, and atomically replaces
   the executable used by `/bin/logwrapper`. It follows a `/system/bin/logwrapper`
   alias if present and backs up the resolved executable once as `logwrapper.real`.
   If the default binary is absent, this step is skipped. Use `--logwrapper PATH`
   to require a specific ARMv7 build. If the device's `/bin` is RAM-backed, changes
   there do not survive a reboot.

3. **Verify live status & `/proc/<pid>/maps`**:
   ```powershell
   python tools\firmware_analysis\m2_integration\deploy_m2_adb.py --status
   ```
   Confirm both `libCustomDspHook.so` and `libCustomDsp.so` show `LOADED`.
   The same command reports `BtTransmitterService` PID/maps, v2.21 LDAC HQ
   and `.qm` translation status, the player DSP + BT Info patch, installed QML
   assets, and the version on disk. A different running version is shown until
   you reboot. It also reports logwrapper stock/custom status and total RSS
   for running logwrapper processes when available.

### Firmware version

On the inspected NW-A40, `/build.prop` links to `/system/build.prop`. The
Sony properties were `ro.sony.version=2.20` and
`ro.sony.swid=03.01.E.2.20.00`, each present twice with identical values.
The player's Unit Information page binds to `DeviceInfoViewModel.softwareVersion`.
The installer updates every copy of these two properties, leaving the rest of
the file unchanged; it does not flash a Sony firmware image. The installed
version defaults to `VERSION`. To override it, add `--version 2.31` (Sony
`N.NN` format) to `--install`.

The original file is saved once as `/system/build.prop.real`. The deployer
checks the staged and final file hashes, permissions, and ownership before
reporting success. Rollback restores the original file byte for byte and
retains the backup.

## Configuration & Hotkeys

- The engine reads the media INI when available, otherwise `/data/custom_dsp/custom_dsp.ini`. The panel updates the active file and mirrors the changed setting to the data fallback when available, without replacing either file's inline filters. Both Sony processes use UID/GID 100; the data INI is group-writable, while the parent directory stays root-owned and non-writable so neither process can replace boot-guard files.
- Copy AutoEQ `.txt` files to `WALKMAN/DSP` or `/data/custom_dsp`. Choose one in the panel or set `preset=filename.txt` in the INI. **Inline EQ** (`preset=none`) restores the filters from the INI. The list refreshes about every two seconds.
- INI changes hot-reload within **250 ms**; bypass transitions crossfade over **50 ms**. The HOLD monitor is **off by default**. Setting `CUSTOM_DSP_HOTKEY=1` in SoundServiceFw's launch environment explicitly re-enables it.

## Emergency Disable & Rollback

- **Quick disable (no ADB needed)**: Create an empty file `/contents/custom_dsp_off` (via USB mass storage) and reboot.
- **Full ADB rollback**:
  ```powershell
  python tools\firmware_analysis\m2_integration\deploy_m2_adb.py --rollback
  ```
  This restores the original binaries (including logwrapper when backed up)
  and the original version properties,
  deletes the installed QML assets, and preserves both DSP INIs and your
  presets. Reboot after rollback.

## Release workflow

Run **NW-A40 Safe Release** manually with `version: 2.31` to build,
package, and scan without publishing. To publish, push a `vN.NN` tag. The
publish job verifies the checksums, attests both archives, and uses the
`release` environment. Configure required reviewers and restrict deployment
to release tags in the repository's environment settings.
