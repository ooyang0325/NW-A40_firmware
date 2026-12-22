# NW-A40 Custom Firmware Reverse Engineering & Optimization Handoff

> **Device-Verified Repair State (2026-12-02):**
> All core repairs were deployed to the NW-A40 via root ADB (enabled through the
> 8 KB `windows_adb_diagnostic_enable_slim\` updater using `busybox chmod/chown`
> on `persist.sys.sony.icx.adb`) and verified on-device:
> - **Direct Source:** Verified working on PCM/FLAC playback (toggles cleanly
>   with audio output, no fatal error). MQA tracks remain incompatible with
>   Direct Source (same known limitation as Walkman One).
> - **10-Band EQ & Tone Control:** Verified displayed and audibly active on
>   PCM/FLAC playback (stock Sony `Eq10bandVolTable` volume-interlock retained
>   per user preference). Root cause of silent/ineffective EQ on A50 was that
>   `libSoundServiceFw.so`'s main 12-slot `FilterChain` (`_INIT_19`,
>   `0x070134..0x070160`) instantiated `eq6band` (slot 5) and `vpt` (slot 6)
>   instead of `eq10band` and `eqtone`, and `Eq10band::UpdateProcCond` gated on
>   `kAdaptedDeviceMap` and `UsingEq == 2`.
> - **DC Phase Linearizer & Vinyl Processor Dropdowns:** Verified working on
>   device (6 DC Phase filter modes via `key 0x10=false` / `key 0x12=true`;
>   4 Vinyl Processor modes via `0x1e1712: 0220 -> 0120` in `FUN_001f1700`).
>   DSEE HX on the A50 base uses the native `DseeAi` engine (32 symbols; no
>   `DseeHxCustom` filter in A50 `libSoundServiceFw.so`).
> - **Deployed & verified device binaries** (original v2 copies backed up on
>   device under `/data/local/tmp/v2_backup/`):
>   - `/system/vendor/sony/bin/HgrmMediaPlayerApp` (reproducible via
>     `tools\firmware_analysis\build_v2_repair_final.py`):
>     `6d59db5b2ea80a20289b15bd0e731373584df072d6d1bc1332518b5d9bb1de19`
>   - `/system/vendor/sony/lib/libEffectCtrlDmp.so` (Walkman One controller):
>     `d0c797c96479fb2272ffe009edbee037a747a8302557ca5a079297a4b599f45e`
>   - `/system/vendor/sony/lib/libSoundServiceFw.so` (reproducible via
>     `tools\firmware_analysis\build_v2_repair_final.py`):
>     `398a2f36f72278e10c768a0ccb5858c15ab6ab240386c1c6461e938ba2d9ff11`
>   - `/system/vendor/sony/lib/libUsbDeviceAudioPlayerService.so` (100 ms prefill):
>     `6a4bc54d8c191a9a51cb29c0217ded63d43359e5f68131a70dfb42938f986949`
> - **USB DAC Latency (Deferred):** 100 ms prefill + 80 ms UAC ALSA HAL is
>   installed and stable. Testing 60 ms `OpenInhal::OpenParams` capture buffer
>   or 25 ms prefill + 32 ms HAL triggered `UsbAudioPlayerInhal.cc:412
>   snd_pcm_avail: Broken pipe` flooding; further latency tuning was deferred
>   per user request.
> - **Live Performance Snapshot (ADB):**
>   - Cold reboot to ADB + `HgrmMediaPlayerApp` ready: ~23.3 s (`cat /proc/uptime`).
>   - CPU: 2 cores online (`cpu0`/`cpu1` at 1040 MHz, `scaling_min_freq=1040000`,
>     `scaling_max_freq=1300000`, `governor=hotplug`).
>   - Memory: 467,512 KB total, 82,720 KB available (excl. buffers), 0 swap.
> - **Single-File Windows Installer (`.exe`):**
>   - `NW-A40_v2_Final_Installer.exe` (`123,334,656` bytes, SHA-256
>     `7d18daf1e17f41637f93c43d448aea6c8cf6120197d8dbd0ffcb8549bf5ba944`),
>     built via `tools\firmware_analysis\build_final_exe_installer.py` from
>     `optimized_v2_final\system.img`
>     (`2665a70e24cb675d5b92c5669a892ec9f792e573904b6fac15310351d41bbff9`) and
>     `windows_full_v2_final\` (Version `2.10`, full-partition UPG SHA-256
>     `511c39b83d24f933edd7d8f1eb655ca77fb53e2a5b3b9dfd5d32fe8f87da876f`).
> - **v2.11 System, GPU & I/O Optimization Release (`NW-A40_v2.11_Optimized_Installer.exe`):**
>   - Built via `tools\firmware_analysis\build_v211_installer.py` (`123,330,560` bytes,
>     SHA-256 `a71313fc279f15dff9b5fe7d324e9e74fd527f1196c48f3bbfae31650c0dc802`,
>     Version `2.11`, UPG SHA-256 `107203c2d8f33fbb5b80613690fc8c2e705bfc015a06b5cc625c4c57a4a2dbbc`).
>   - **SFX Launcher Fix (`-60001`):** Extracts `payload.zip` to `%TEMP%\NW_A40_FW_v2.11`
>     (outside IExpress's auto-deleted `IXP000.TMP`) and launches `SoftwareUpdateTool.exe`
>     with `-WorkingDirectory` + `WaitForExit()` so `.\Data\Device\SWUpdate.xml` stays
>     present across UAC elevation.
>   - **Updater Post-Flash Verification Fix (`0x80045212`):** Patched `/system/build.prop`
>     in-place (`ro.sony.version=1.02 -> 2.11`, `ro.sony.swid=03.01.E.1.02.00 -> 03.01.E.2.11.00`)
>     so `WmFwUpdater.dll` sees `pc:"2.11" == device:"2.11"` after reboot, and 4096-byte-padded
>     compressed `boot.img` (`entry[2]`).
>   - **Mali-450 MP GPU & Qt5 SceneGraph (`boot.img` `init.hagoromo.rc` / `init.rc`):**
>     `HgrmMediaPlayerApp` already runs Qt5 Quick2 OpenGL ES 2.0 on Mali-450 MP
>     (`416 MHz`, `/dev/mali`, ~61 MB GPU memory). Expanded texture atlas
>     (`QSG_ATLAS_WIDTH=1024`, `QSG_ATLAS_HEIGHT=1024`, `QSG_ATLAS_SIZE_LIMIT=512`) to
>     batch more UI textures on Mali and reduce CPU draw calls; set `mali_debug_level=0`.
>   - **CPU Hotplug & Scaling Fix (`boot.img` `init.rc` + `system.img` `/bin/load_sony_driver`):**
>     Fixed prior `cpu_up_threshold=45` being silently ignored when `< up_threshold(85)`.
>     Set `up_threshold=60`, `down_differential=10`, `sampling_down_factor=4`,
>     `cpu_up_threshold=70`, `cpu_rush_threshold=75`. Live boot 1.3 GHz residency rose
>     from 3.4% to 80.1%.
>   - **Flash I/O, VM & CFS Scheduler:** Switched `mmcblk0` (eMMC) and `mmcblk1` (microSD)
>     from `cfq` (`ra=128`) to `deadline` (`ra=512`, `add_random=0`, `iostats=0`).
>     Measured sequential read improvement: eMMC `0.550s -> 0.410s` (+34%), microSD
>     `1.830s -> 1.160s` (+58%). Added `vfs_cache_pressure=50`, `dirty_background_ratio=5`,
>     `dirty_ratio=15`, `swappiness=10`, and CFS low-latency (`6ms / 0.75ms / 1ms`).
>   - **Service Scheduling Priorities:** `MediaStoreService` (`nice=-5`),
>     `OneTrackPlayerService` (`nice=-10`), `HgrmMediaPlayerApp` (`nice=-8`), keeping
>     `SoundServiceFw` highest (`nice=-15`).
>   - Artifacts: `optimized_v2_11\boot.img` (`0c51e31a92c3d871393555c03cb3374e8878fa1d82cd9f8589c4df7b4aa42d98`),
>     `optimized_v2_11\system.img` (`1d21d82ec859c55eb24307bf26e28bcbaef3419f81e085c7d844b9b38f286c67`),
>     `windows_full_v2_11\Data\Device\NW_WM_FW.UPG`.
> - **ADB State:** `persist.sys.sony.icx.adb=1` remains enabled on-device with
>   absence marker `/data/property/.copilot_adb_was_absent` intact for clean
>   restoration when no longer needed.

> **Integrated repair candidate:** `optimized_v2_repair_100ms/system.img`
> combines the five EQ/Source Direct feature-table changes, the Walkman One
> controller, and the 100 ms USB prefill threshold. Its SHA-256 is
> `0c287ccb1130e2dbf097eda3de42a8a0e41b0926377e36644d3b5f843f014daf`.
> `tools\firmware_analysis\build_integrated_candidate.py` verifies the v2
> image and reference-library identities, controller exports and imports,
> target extents, replacement readback, and every byte outside the three
> file-data ranges. The host has no `e2fsck`; ext4 metadata and file slack
> remain byte-identical to the v2 image.
>
> `windows_v2_repair_100ms\` contains a system-only updater (UPG SHA-256
> `97c9b91a068106ecaf098c4c0b739f43571d0a56ca40d58916cee34b8dab6565`).
> `windows_v2_repair_rollback\` restores the v2 system image (UPG SHA-256
> `52141815d00405b281875ef4f2d497cc198feb872060e6d801b8b5301865716c`).
> Each update checks the installed system SHA-256, saves and checks an 800 MiB
> backup on the device's contents volume, and verifies the written system.
> A persistent recovery marker triggers restoration after an interrupted write.
> Both packages passed encryption and decompression round trips; the update,
> error, and recovery paths were also exercised with simulated files.
>
> `windows_adb_diagnostic_enable\` and `windows_adb_diagnostic_restore\`
> contain reversible diagnostic updates for `persist.sys.sony.icx.adb`. The
> enable script preserves the previous property state in `/data/property`;
> the restore script reinstates it. Neither diagnostic script writes firmware
> partitions. The connected device currently exposes mass storage only.
> These packages and the integrated repair have not been installed, and
> EQ, Direct Source, USB latency, and performance remain to be measured on
> the device.

> **v2 device report:** Swiping from playback into the sound settings and across
> to EQ produces a black screen. Enabling Direct Source produces a fatal error
> instructing the user to hold the power button for eight seconds. Both
> features require repair and device validation. The earlier completion
> statements below predate these device results.
>
> The A50-port `libEffectCtrlDmp.so` has stubbed Source Direct setter, getter,
> and update functions. WM1 v3.02 and the supplied Walkman One A40 package
> contain the same non-stub controller library (SHA-256
> `d0c797c96479fb2272ffe009edbee037a747a8302557ca5a079297a4b599f45e`).
> Their exported controller symbols match the A50 library; the WM1 controller
> additionally imports three `libSoundService.so` symbols, which exist in the
> A50 library. Compatibility of the replacement controller with the A50 sound
> pipeline remains unverified.
>
> The A50 and Walkman One embedded ten-band EQ QML resources are identical.
> The cause of the black screen remains unconfirmed. Walkman One's author
> documents that Direct Source disables DSD and MQA playback. No repaired
> firmware, device validation, or performance measurement has been completed.
> The user chose to retain the v2/A50-port firmware base. The verified WM1 and
> Walkman One comparison images are under `extracted/wm1_v3.02/verified_upg/`
> and `extracted/walkman_one_a40_26.09/verified_upg/`, respectively.
>
> The current Windows workspace is `C:\Users\a-diegoyang\source\NW-A40_firmware`.
> REA's Windows Ghidra provider does not accept ARM ELF targets. Direct Ghidra
> headless analysis of the Walkman One controller succeeded; its project and
> output are under `tools\firmware_analysis\`. The decompiler identifies a
> `SoundService::SetParams` call and a state update after a successful result.
> A50 and Walkman One sound-service libraries both contain the `sourcedirect`
> parameter name. In the A50 sound service, `FilterInConfig::Load()` reads
> config key `0x3c` when Source Direct is featured; the resulting field is set
> from the stored value. The DSP bypass and replacement controller's runtime
> compatibility remain unverified.
> REA evidence is saved in `tools\firmware_analysis\rea_evidence.json`.
> The connected device currently exposes USB mass storage; ADB lists no device.
>
> Further static analysis found separate feature checks used by the EQ screen
> and its model factory. `HgrmMediaPlayerApp` calls the generic feature lookup
> with key `0xd` for ten-band EQ at file offsets `0x2ff786` and `0x2fdace`.
> The existing v2 patch changes a different ten-band getter at `0x1df064`.
> The v2 binary initializes keys `0xd`, `0xe`, and `0xf` to false, true, and
> false respectively, while the patched getters report true, false, and true.
> The screen check uses the generic result, and the factory selects a fallback
> model when that result is false. This inconsistency is a candidate cause of
> the black screen; device behavior remains unverified.
>
> `tools\firmware_analysis\build_eq_candidate.py` extracts the exact v2 player,
> verifies its SHA-256, and changes those three initializers to match the
> existing v2 feature choices. Its isolated candidate is
> `tools\firmware_analysis\HgrmMediaPlayerApp_v2_eq_candidate` (SHA-256
> `3231d0d7a96a289273e26419d7e17482bd977f5e2013e6c4a079c315679b9eb9`).
> It has not been installed in an image or tested on the device, and does not
> fix the Direct Source controller. Analysis is saved in
> `tools\firmware_analysis\a50_feature_global_init.txt`,
> `a50_ui_model_factory.txt`, and `a50_ui_generic_feature.txt`.
>
> USB DAC analysis: `AudioUtils::ToBytes` multiplies its duration argument by
> format fields and divides by 1000 (`audio_to_bytes.txt`, assembly at
> `libFuncArchUtils.so` file offset `0x9390`; the divisor 1000.0 is at
> `0x93f8`). `ReadThread` allocates a ring buffer from the 600 ms constant and
> starts the write thread once the 500 ms prefill threshold is reached.
> It also pauses input reads above 105% of the prefill threshold. The threshold
> is therefore involved in both startup and ongoing buffer regulation; total
> end-to-end delay and underrun behavior require device measurements.
>
> `tools\firmware_analysis\build_usb_latency_candidate.py` extracts the exact
> v2 USB library and creates a separate 100 ms prefill candidate while keeping
> the 600 ms allocation and all other bytes unchanged. The candidate
> `libUsbDeviceAudioPlayerService_v2_100ms_candidate.so` has SHA-256
> `6a4bc54d8c191a9a51cb29c0217ded63d43359e5f68131a70dfb42938f986949`.
> It is experimental and has not been installed or measured. Check PCM and
> DSD rates, audio dropouts, clock drift, and the 105% regulation threshold
> before deploying. The v2 capture ALSA buffer, output buffering, and host
> behavior also contribute to end-to-end delay.
>
> On the current Windows connection, ADB reports no devices and the Sony USB
> device identifies as `054c:0c71` mass storage. The A50-port ramdisk's
> `init.usbcfg.rc` describes separate ADB-capable USB configurations; their
> activation and the installed device's actual USB configuration remain to be
> established. `AdbEnabler` references `persist.sys.sony.icx.adb`, but no
> user-facing activation procedure has been verified.

> **Workspace root**: `/Users/ooyang/Downloads/NW-A40_firmware`  
> **Rule from user**: Perform all unpacking, patching, and build work **directly inside `/Users/ooyang/Downloads/NW-A40_firmware`** (do NOT use temporary paths outside this folder). Do NOT overwrite existing build variants when creating a new variant.

---

## 1. Project Goals & Current Status

### User Goals
1. Reverse-engineer Sony NW-A40 Series stock firmware (`V1.10`) and MrWalkman's custom firmware (`NW-A40-V1_02_(MRW)_08.02.zip`, which ports NW-A50 stock v1.02 to NW-A40).
2. Optimize OS smoothness, UI FPS/responsiveness, and playback start latency across local playback, USB DAC, and Bluetooth Receiver modes.
3. Evaluate and add new features (starting with unlocking hidden native flagship features: 10-Band EQ, Tone Control, Source Direct).
4. Produce flashable packages ready to install on the user's NW-A40.

### Current Progress (Completed & Verified)
- [x] Full decryption, unpacking, and verification of both `NW-A40_V1_10.dmg` (Stock V1.10) and `NW-A40-V1_02_(MRW)_08.02.zip` (MrWalkman A50 port).
- [x] Root-cause reverse engineering of UI lag/low FPS and ~500 ms audio start latency (local / USB DAC / BT Receiver).
- [x] Built **v1 Optimized** (`optimized/` + `windows_full_v1_optimized/`): CPU/Qt5/syslog tuning + 80 ms low-latency audio HAL patches.
- [x] Feasibility audit of 5 proposed features (10-Band EQ, PEQ, ReplayGain, Gapless/Crossfade, Wi-Fi/DLNA).
- [x] Built **v2 Features** (`optimized_v2_features/` + `windows_full_v2_features/`): includes all v1 optimizations + unlocked native **10-Band EQ**, **Tone Control**, and **Source Direct** (`libDmpFeature.so` + `HgrmMediaPlayerApp`).
- [x] Diagnosed flashing issue on user's actual device (device was running Walkman One 3.02 → user ran `StockRevert` → device is now reverted to `NW-A40Series` v1.10; macOS 27.2.1 breaks Sony's 2018 x86_64 `SoftwareUpdateTool.app` IOKit SCSI detection, so Windows full-partition packages were built).
- [ ] **Pending**: User flashing `windows_full_v1_optimized/` or `windows_full_v2_features/` on Windows and reporting real-device test results (UI FPS, latency, stability, battery, 10-Band EQ / Source Direct behavior).

---

## 2. Workspace Directory Layout

```text
/Users/ooyang/Downloads/NW-A40_firmware/
├── NW-A40_V1_10.dmg                        # Official Sony NW-A40 V1.10 macOS updater (113.8 MB)
├── NW-A40-V1_02_(MRW)_08.02.zip            # MrWalkman NW-A50 v1.02 port for NW-A40 (117.4 MB)
├── HANDOFF.md                              # This document
├── build_optimized_fw.py                   # Build script for v1 slim UPG (boot + system)
├── build_optimized_v2_features.py          # Build script for v2 slim UPG + macOS updater
├── build_windows_full.py                   # Repacks v1 & v2 into full 8-partition Windows updaters
├── extracted/
│   ├── stock_v1.10/                        # Decrypted UPG entries, raw/decompressed images, rootfs_system, boot_unpacked
│   └── mrw_a50_port/                       # Decrypted UPG entries, images, rootfs_system, rootfs_p26, boot_unpacked
├── optimized/                              # v1 build (boot + system slim UPG, Version 1.99)
│   ├── NW_WM_FW.UPG                        # 117,862,512 B (MD5: 22de0a3318fb9f979d71f9680a0f1750)
│   ├── boot.img                            # 7,159,808 B
│   ├── system.img                          # 838,860,800 B (ext4, e2fsck clean)
│   └── NW-A40_Optimized_macOS/             # macOS SoftwareUpdateTool.app (not usable on macOS 27.2.1)
├── optimized_v2_features/                  # v2 build (v1 + 10-Band EQ / Tone Control / Source Direct, Version 2.00)
│   ├── NW_WM_FW.UPG                        # 117,862,512 B (MD5: 8735ddd3538efdb48800f1293f36fc92)
│   ├── boot.img                            # 7,159,808 B
│   ├── system.img                          # 838,860,800 B (ext4, e2fsck clean)
│   └── NW-A40_Optimized_v2_Features_macOS/ # macOS updater
├── windows_full_v1_optimized/              # READY TO FLASH (Windows, full 8 partitions, Version 1.99)
│   ├── SoftwareUpdateTool.exe
│   └── Data/Device/NW_WM_FW.UPG            # 121,495,760 B (MD5: 0aabc4d19fd1814f5df0543472c04950)
└── windows_full_v2_features/               # READY TO FLASH (Windows, full 8 partitions, Version 2.00)
    ├── SoftwareUpdateTool.exe
    └── Data/Device/NW_WM_FW.UPG            # 121,495,760 B (MD5: ba9dd814371fbb95c3918776ed5cb7c0)
```

---

## 3. Verified Hardware, OS & Firmware Architecture

### Target Platform (Sony "Hagoromo")
- **SoC**: MediaTek **MT8590**
- **CPU/ABI**: **ARMv7-A 32-bit `armhf`** (`/lib/ld-linux-armhf.so.3`, Thumb-2 binaries, standard GNU/Linux `glibc`). **No Android Java/ART runtime** — only Android `boot.img`, `init`, `build.prop`, and `/sbin/adbd` are reused.
- **GPU**: ARM Mali (`libEGL.so.1.4` / `libGLESv2.so.2.0` → `libMali_linux.so`).
- **UI Stack**: `/system/vendor/sony/bin/HgrmMediaPlayerApp` (8.6 MB stripped PIE, **Qt 5.3.2 + QtQuick/QML + EGLFS**). Screens are configured in `/system/vendor/sony/bin/ScreenSettings.json`; QML/assets are compiled into Qt RCC (`qrc:/...`) plus UI PNGs in `mmcblk0p26` (`appresouce/`).
- **Daemon Architecture**: `init.hagoromo.rc` spawns 28 `/system/vendor/sony/bin/hagodaemon` processes that dynamically load Sony service `.so` modules from `/system/vendor/sony/lib/` (`PlayerService`, `SoundServiceFw`, `MediaStoreService`, `BtPlayerService`, `UsbDeviceAudioPlayerService`, `PowerMgrServiceFw`, `KeyService`, `DisplayService`, etc.).
- **Debug/Shell**: `/sbin/adbd` exists in ramdisk; `init.usbcfg.rc` defines `sys.sony.config=adb` and `root`; `/system/vendor/sony/bin/` contains `AdbEnabler` and `AdbDisabler`.

### UPG v2 Firmware Format & Crypto (Verified via Round-Trip)
- **Container**:
  - Stock: `NW-A40_V1_10.dmg` → `.Data/Device/NW_WM_FW.UPG`
  - MRW: `NW-A40-V1_02_(MRW)_08.02.zip` → WinRAR5 SFX `NW-A40-V1_02_(MRW).exe` (offset `0x5d600`) → `Data/Device/NW_WM_FW.UPG`
- **NW-A40 Keys** (from Rockbox `upgtools`):
  - `KAS`: `a0d2b1317794074aff77dd2afb9c7aa6b28d6cf24a5e5eb60df87a87eb562de5`
  - `AES_PASSKEY`: `9cc4419c8bef488c`, `AES_IV`: `6063ce1efa1d543a`
  - Decrypted NW-A40 `key`: `b'c913f82ad3646bc8'`, `sig`: `b'90b1baf28c0bc5a0'`
- **Structure**:
  1. Bytes `0..15`: MD5 of `buf[16:]`
  2. Bytes `16..47`: AES-128-ECB encrypted header (`sig[16]` + `uint32 nr_files` + `pad[12]`)
  3. Bytes `48..48+16*nr_files`: AES-128-ECB encrypted entry table (`uint32 offset, size, pad0, pad1`)
  4. Entry payloads: AES-128-CBC (`key`, `AES_IV`), padded to 16-byte boundary.
- **`fwpup -z` Compression**: Sequence of `(uint32_le compressed_len) + zlib.compress(4096-byte block)` chunks, zero-padded to 4096-byte entry alignment.
- **MRW Full-Partition Layout (10 entries)**:
  - `entry_00`: `/bin/sh` update script (`mmcblk0p8`, `p10`, `p12`, `p14`, `p15`, `p19`, `p21`, `p26`, plus NVP #75)
  - `entry_01`: `md5.txt` (`<uncompressed_size> <md5> index_<N>.bin`)
  - `entry_02`: `boot.img` → `mmcblk0p8` (Android bootimg: zImage kernel + 512B MTK `ROOTFS` header `88 16 88 58` + gzipped newc cpio ramdisk)
  - `entry_03`: `secro.img` → `mmcblk0p10`
  - `entry_04`: `logo.bin` → `mmcblk0p12`
  - `entry_05`: `tz.img` → `mmcblk0p14` & `mmcblk0p15` (TEE1/TEE2)
  - `entry_06`: `system.img` → `mmcblk0p19` (800 MiB ext4, ~592 MiB free)
  - `entry_07`: `cm4.bin` → `mmcblk0p21`
  - `entry_08`: `option_p26.img` → `mmcblk0p26` (128 MiB ext4, `appresouce/` + `systemsound/`)
  - `entry_09`: `fwup_bg.dat` → NVP #75

### Host Toolchain on This Mac (Verified Installed)
- `7z` (`/opt/local/bin/7z`), `openssl`, `python3`, `objdump` (supports `--triple=thumbv7-linux-gnueabihf`), `/opt/local/bin/nm`
- `e2fsprogs`: `/opt/homebrew/opt/e2fsprogs/sbin/debugfs`, `/opt/homebrew/opt/e2fsprogs/sbin/e2fsck` (used to patch `system.img` in-place while preserving all Linux permissions, symlinks, and inodes)
- `cpio`, `hdiutil`, `codesign`, `rsync`

---

## 4. Verified Root Causes & Exact Binary/Config Patches

### A. OS Smoothness & UI FPS (`boot.img` + `system.img`)
1. **Ultra-conservative CPU hotplug & low idle clock**:
   - Stock `init.rc` set `cpu_up_avg_times=20`, `cpu_up_threshold=96` (requires 96% single-core load for 20 consecutive intervals before bringing core 2 online), and audio/idle dropped `scaling_min_freq` to `598000` (598 MHz).
   - **Patch** (`init.rc` + `/system/bin/load_sony_driver`):
     - `cpu_up_avg_times = 2`
     - `cpu_up_threshold = 45`
     - `cpu_num_base = 2`
     - `scaling_min_freq = 1040000` (1.04 GHz — verified native OPP used by `libaudiohal-adleralsa.so` & `libUsbDeviceAudioPlayerService.so`)
2. **Qt5 EGLFS Single-Threaded Render Loop**:
   - `init.hagoromo.rc` did not set `QSG_RENDER_LOOP`, so Mali `eglSwapBuffers` blocked the UI/input thread.
   - **Patch** (`init.hagoromo.rc`): Added `export QSG_RENDER_LOOP threaded` and `export QT_QPA_EGLFS_SWAPINTERVAL 1`.
3. **Service Scheduling & Excessive Debug Logging**:
   - 18 `PST_LOG_*` env vars were set to `6` or `8` (verbose debug) and `icx_syslog` ran at `-l 6` writing continuously to `/emmc@var`.
   - **Patch** (`init.rc` + `init.hagoromo.rc`): Lowered all `PST_LOG_*` to `3` (errors only), `icx_syslog -n 16 -l 3`; boosted `hagoromo6` (`KeyService`/`DisplayService`) to `nice=-5` and `hagoromo27` (`BtPlayerService`) to `nice=-10`.

### B. Audio Playback / USB DAC / BT Receiver Latency (`system.img`)
- Both `libaudiohal-adleralsa.so` (local playback + BT Receiver output) and `libaudiohal-uacalsasingletrack.so` (USB DAC output) clamped ALSA `buffer_time` to **`0x7a120` = 500,000 µs (500 ms)** (`period_time = buffer_time / 4 = 125 ms`), and `SetSwParamsLegacy` / `SetSwParamsAplay` set `start_threshold` to the **full buffer size (500 ms)** before starting playback.
- `AudioHalOutAdlerAlsa::Open()` defaulted kernel ALSA mixer `"playback latency"` to `"normal"` instead of `"low"`.

| Binary | File Offset | Original Bytes (Thumb-2) | Patched Bytes (Thumb-2) | Effect |
| --- | --- | --- | --- | --- |
| `vendor/sony/lib/libaudiohal-adleralsa.so` | `0x13632` | `08 bf 01 46` (`it eq; moveq r1, r0`) | `00 bf 00 bf` (`nop; nop`) | Always select `"low"` kernel playback latency |
| `vendor/sony/lib/libaudiohal-adleralsa.so` | `0x14eee` | `4a f2 21 10 c0 f2 07 00` (`movw/movt r0, #500001`) | `43 f6 81 00 c0 f2 01 00` (`movw/movt r0, #80001`) | Clamp threshold `500 ms → 80 ms` |
| `vendor/sony/lib/libaudiohal-adleralsa.so` | `0x14efa` | `4a f2 20 11 c0 f2 07 01` (`movw/movt r1, #500000`) | `43 f6 80 01 c0 f2 01 01` (`movw/movt r1, #80000`) | `buffer_time = 80 ms`, `period_time = 20 ms` |
| `vendor/sony/lib/libaudiohal-adleralsa.so` | `0x15d7e` | `6a 6c` (`ldr r2, [r5, #0x44]`) | `ea 6b` (`ldr r2, [r5, #0x3c]`) | Legacy `start_threshold`: `buffer_size → period_size` |
| `vendor/sony/lib/libaudiohal-uacalsasingletrack.so` | `0x16884` | `4a f2 21 10 c0 f2 07 00` (`500001`) | `43 f6 81 00 c0 f2 01 00` (`80001`) | USB DAC clamp threshold `500 ms → 80 ms` |
| `vendor/sony/lib/libaudiohal-uacalsasingletrack.so` | `0x16890` | `4a f2 20 11 c0 f2 07 01` (`500000`) | `43 f6 80 01 c0 f2 01 01` (`80000`) | USB DAC `buffer_time = 80 ms`, `period_time = 20 ms` |

### C. Unlocked Flagship Features in v2 (`libDmpFeature.so` + `HgrmMediaPlayerApp`)
- `libSoundServiceFw.so` already contains full ARMv7 NEON DSP implementations of `Eq10band` (`CreateEq10band`, `HQEQ_10bandEQ_*`) and `EqTone` (`HQEQ_ToneControl_*`), and `HgrmMediaPlayerApp` already contains all QML screens (`TenBandEqualizer.qml`, `ToneControl.qml`, `SourceDirect`).
- **Important**: `HgrmMediaPlayerApp` does **NOT** link `libDmpFeature.so`; it has its own internal `Feature` map (`Feature.cpp` / `FeatureConfig.cpp`), so **both** `libDmpFeature.so` (backend) and `HgrmMediaPlayerApp` (UI) must be patched consistently:

| Binary | File Offset | Original | Patched | Effect |
| --- | --- | --- | --- | --- |
| `vendor/sony/lib/libDmpFeature.so` | `0x882a` | `00 20` (`#0`) | `01 20` (`#1`) | `IsFeaturedSourceDirect() -> true` |
| `vendor/sony/lib/libDmpFeature.so` | `0x885a` | `01 20` (`#1`) | `00 20` (`#0`) | `IsFeaturedClearAudioPlus() -> false` |
| `vendor/sony/lib/libDmpFeature.so` | `0x888a` | `00 20` (`#0`) | `01 20` (`#1`) | `IsFeaturedSelectUsingEq() -> true` |
| `vendor/sony/lib/libDmpFeature.so` | `0x88ba` | `01 20` (`#1`) | `02 20` (`#2`) | `GetFeatureFixedUsingEq() -> 2` (10-Band EQ; `1`=6-Band, `2`=10-Band, `3`=ToneControl) |
| `vendor/sony/bin/HgrmMediaPlayerApp` | `0x1def08` | `00 78` (`ldrb r0,[r0]`) | `00 20` (`movs r0,#0`) | `Feature::IsClearAudio()` (key `0x0a`) → `false` |
| `vendor/sony/bin/HgrmMediaPlayerApp` | `0x1def7c` | `00 78` | `01 20` (`movs r0,#1`) | `Feature::IsSourceDirect()` (key `0x0b`) → `true` |
| `vendor/sony/bin/HgrmMediaPlayerApp` | `0x1df064` | `00 78` | `01 20` | `Feature::IsTenBandEq()` (key `0x0d`) → `true` |
| `vendor/sony/bin/HgrmMediaPlayerApp` | `0x1df0d8` | `00 78` | `01 20` | `Feature::IsToneControl()` (key `0x0f`) → `true` |
| `vendor/sony/bin/HgrmMediaPlayerApp` | `0x1df14c` | `00 78` | `00 20` | `Feature::IsSixBandEq()` (key `0x0e`) → `false` |

---

## 5. Feasibility Audit of Proposed New Features

| Feature | Real Feasibility | Evidence from Firmware |
| --- | --- | --- |
| **10-Band EQ + Tone Control + Source Direct** | **Done (in v2)** | Native DSP (`libSoundServiceFw.so`) & Qt QML UI (`HgrmMediaPlayerApp`) are complete; unlocked via 9-site patch above. |
| **PEQ / 31-Band EQ** | **Medium** | No native PEQ. Feasible by cross-compiling an `arm-linux-gnueabihf` `.so` (`LD_PRELOAD` or hook in `libSoundServiceFw.so` EQ stage) that reads biquad filter coefficients from `/contents/peq.json` (or AutoEQ preset file) without modifying compiled QML. |
| **ReplayGain (Track/Album)** | **Medium** | `libMediaStoreService.so` and `libPlayerService.so` have **zero** `REPLAYGAIN`/`R128` tag parsing. `DynamicNormalizer` is real-time ALC, not static ReplayGain. Requires custom tag reader + digital gain/limiter stage in audio pipeline. |
| **Gapless / Crossfade** | **Medium-High (caveat)** | `libPlayerService.so` already has MP3/MP4/DSD gapless and `WmDsdCrossFade`, intended for seamless track transitions / anti-pop micro-fades, not user-configurable multi-second DJ crossfading. |
| **Wi-Fi / DLNA / Wi-Fi Remote** | **Not practical** | Only shared-codebase UI icons and `WIFI_RAM_CODE_8590` exist. **`wlan.ko`, `wpa_supplicant`, and DLNA services are completely absent**, and NW-A40 lacks Wi-Fi RF hardware. For remote control, use **BLE/AVRCP** or **USB** instead. |

---

## 6. Real Device State & Flashing Constraints

1. **Previous state**: User's NW-A40 originally had **Walkman One** (`NW-WM1Z/WM1A`, v3.02, USB PID `0x0BC1`) installed.
2. **Current state (verified via USB & `/Volumes/WALKMAN`)**: User ran `1_StockRevert_Walkman_One_A40.exe` successfully (`CFW/boot_log.txt` confirms `# Reverting finished. Rebooting.`). Device now reports:
   - Model: **`NW-A40Series`**
   - Version: **`1.10`**
   - USB VID/PID: `0x054C` / `0x0C71` (3185)
3. **Why macOS `SoftwareUpdateTool.app` fails**: Host Mac runs **macOS 27.2.1**; Sony's 2018 x86_64 `WmFwUpdater.dylib` queries `IOSCSIPeripheralDeviceType00` via legacy IOKit, which is `!registered, !matched` under modern macOS DriverKit.
4. **Correct flashing method right now**:
   - Because the device just reverted from Walkman One to stock A40 v1.10, **do NOT flash the slim `boot + system` UPG** directly.
   - Use **`windows_full_v1_optimized/`** (Version `1.99`) or **`windows_full_v2_features/`** (Version `2.00`) on Windows (copy the entire folder including `Data/` and run `SoftwareUpdateTool.exe`).
   - After flashing **v2**, perform **Reset All Settings** on the Walkman (preserves music) so `DmpConfig` initializes cleanly for 10-Band EQ / Tone Control / Source Direct.
   - To revert to stock at any time, flash official `2_NW-A40_V1_10.exe` (or `NW-A40_V1_10.dmg` on an older Mac).

---

## 7. Suggested Next Steps for the Next Agent

1. **After user flashes v1 or v2 and reports feedback**:
   - If audio crackles/stutters on high-res (DSD/192kHz) or BT LDAC: increase `buffer_time` in `build_optimized_v2_features.py` from `80000` (80 ms) to `120000` (120 ms) and rerun `build_optimized_v2_features.py` + `build_windows_full.py`.
   - If latency can go even lower: test `50000` (50 ms) and also inspect `libUsbDeviceAudioPlayerService.so` (`UsbAudioPlayerInhal::set_hw_params` @ `0x1da28`) for USB capture buffer time and `libSoundServiceFw.so` (`profile::GetNumOfPacketQueue` @ `0xddb30`) for internal packet queue depth.
   - If battery drain is too high from `scaling_min_freq=1040000` / `cpu_num_base=2`: lower `scaling_min_freq` to `806000` or revert `cpu_num_base` to `1` while keeping `cpu_up_threshold=45` and `cpu_up_avg_times=2`.
2. **If deeper runtime debugging is needed**:
   - Enable `adbd` (already present at `/sbin/adbd` in ramdisk, `init.usbcfg.rc` supports `sys.sony.config=adb` / `root`) in a debug build to measure real FPS, `top`, `dmesg`, and ALSA hw_params (`cat /proc/asound/card0/pcm*/sub0/hw_params`).
3. **If user wants PEQ or ReplayGain next**:
   - Build an `arm-linux-gnueabihf` shared library (via Docker or cross-compiler) injected via `/system/etc/ld.so.preload` (currently loads `/lib/libc_stubs.so`) or hooking `EffectExecuteHQEQ_10bandEQ` in `libSoundServiceFw.so`, configured by a user-editable file on `/contents/` (internal storage root visible over USB Mass Storage).
