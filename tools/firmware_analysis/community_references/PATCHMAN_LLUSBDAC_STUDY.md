# Engineering Investigation: `farukuruc/Patchman` & `zhangboyang/llusbdac`

Report comparing both public repositories against the **Sony NW-A40 (MrWalkman A50-port)** firmware project (`v2.20` / `v2.21` / Milestone 2).

---

## 1. `farukuruc/Patchman` (v2.0 for Sony NW-A55 / Walkman One 3.02)

**Repo:** `https://github.com/farukuruc/Patchman` (commit `fed9230391dc78f762d52b3ed4321fc2192ba096`)

### 1.1 Features Unlocked / Patched
- **External Parametric EQ (`libsony_peq.so`)**: Loads `.txt` profiles from `/contents/PEQ` with Classic and Precise (FluidEQ analog-matched biquads) modes, plus Stereo Channel Swap and an Audio Path screen. Does **not** patch `libSoundServiceFw.so`, `libEffectCtrlDmp.so`, or `libBtMw.so`.
- **UI & Library UX**: Metallic Cassette screen, Album Years & 4-mode sorting via `LD_PRELOAD` (`native-years.c`), Go to Album/Artist, Artist Photos, compact top bar.
- **Boot & Audio Safety**: `boot-guard.sh` requires a cable-free boot to verify audio output before confirming; `player-launch.sh` uses atomic `mkdir` on `boot-$BOOT` so crash loops fall back to stock `HgrmMediaPlayerApp`.

### 1.2 Actionable Takeaways for NW-A40
- **In-place Qt RCC QML Patching**: Same fixed-slot zlib technique as our `patch_v221_bt_ui.py --bt-info`, proven to scale cleanly across 25+ QML slots.
- **Zero-Qt-SDK QML ↔ Native IPC**: Setting `QML_XHR_ALLOW_FILE_READ=1` & `QML_XHR_ALLOW_FILE_WRITE=1` lets QML `XMLHttpRequest` communicate via JSON/command files with an `inotify` daemon, avoiding any need to build Sony's Qt5 ARM SDK.
- **Atomic Boot-Guard**: Directly adoptable for Milestone 2 (`libCustomDsp.so` / USB-to-BT bridge) to prevent soft-bricks.

---

## 2. `zhangboyang/llusbdac` (v3.0 for Sony NW-ZX300 Series)

**Repo:** `https://github.com/zhangboyang/llusbdac` (commit `eeb31d53310c9cbf159f84a18de493cd2c31fcfc`)

### 2.1 How `llusbdac` Achieves ~50 ms End-to-End USB DAC Latency
- Deploys a **loadable kernel module (`llusbdac.ko`)** via `/system/bin/load_sony_driver` without rebuilding the kernel image.
- Dynamically swaps `supported_functions[8]` (`audio_func`) at runtime via `kallsyms_lookup_name` with an in-kernel UAC 2.0 gadget driver (`uac2.c`, PCM 16/24/32-bit, 44.1–384 kHz, MT8590 `musb` DMA cache-sync fix).
- Runs a `SCHED_RR` kernel thread (`llusbdac_player` pinned to CPU 0) writing directly to `/dev/snd/pcmC0D0p` with 1 ms period, 4 ms target inflight, and 16 ms buffer, coupling `hw_ptr` ISR feedback to UAC2 async feedback.

### 2.2 Applicability to NW-A40 USB-Audio-to-BT-Transmitter + DSP
- **Cannot be used directly as-is for BT TX** (writes only to local I2S `/dev/snd/pcmC0D0p`, bypassing userspace DSP & BT).
- **Explains our `hw:4,0` 80–100 ms `Broken pipe` floor**: Stock `f_uac2` + userspace `hw:4,0` lacks tight `hw_ptr`-coupled feedback.
- **Pragmatic Path B Strategy**: Keep `hw:4,0` at 80–100 ms with `SCHED_RR`/`SCHED_FIFO` + v2.11 `cpufreq` tuning for the initial USB-to-BT prototype (since BT codec/air latency is already 25–150 ms); reserve a `llusbdac`-style `uac2.c` kernel module only if USB capture jitter later becomes a measured bottleneck.
