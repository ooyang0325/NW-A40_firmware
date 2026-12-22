# Architectural Investigation: `unknown321/wampy` & Applicability to NW-A40 Firmware

## Executive Summary

[`unknown321/wampy`](https://github.com/unknown321/wampy) is **not** a QML plugin, Qt resource patch, or `LD_PRELOAD` UI hook into `HgrmMediaPlayerApp`. Instead, it uses a **split multi-process architecture** built around three mechanisms:
1. **Qt QPA Platform Plugin Replacement (`libqeglfs.so`)**: Replaces `/system/vendor/sony/plugins/platforms/libqeglfs.so` with a custom-compiled Qt 5.3.2 EGLFS plugin that runs *inside* `HgrmMediaPlayerApp`, walks the live QML/QObject tree, exposes a Unix-socket Protobuf RPC server (`/tmp/wampy.sock`), and hides/shows `HgrmMediaPlayerApp` via `QWindow::hide()` / `show()`.
2. **Standalone EGL/GLESv2 Overlay Process (`wampy`)**: A separate C++11 Dear ImGui + patched-GLFW binary started at boot (`init.wampy.rc`) that sleeps until the Hold switch toggles, hides `HgrmMediaPlayerApp`, and renders directly to `/dev/graphics/fb0` via Mali OpenGL ES 2.0.
3. **Companion Service Bridge (`pstserver` + `LD_PRELOAD` shims)**: A standalone `clang++`/`libc++` daemon (`pstserver`) for Sony's `DmpConfig`/`DmpFeature`/`Tuner`/`AudioAnalyzer` APIs over POSIX shared memory (`shm_open` + `sem_t`), plus `LD_PRELOAD` hooks on `SoundServiceFw` (`libsound_service_fw.so`) and `PlayerService` (`libdmp_feature.so`).

For our NW-A40 (MrWalkman A50-port) roadmap, `wampy` exposes a **critical C++ ABI pitfall** in our current `v221_bt_plugin.cpp` design (Sony's `libBtTransmitterService.so` uses `libc++` `std::__1::`, whereas Sony's Qt5 runtime uses `libstdc++`), and provides a zero-Qt-SDK alternative for v2.21 BT info as well as a clean, low-risk **ImGui + `QWindow::hide()`** blueprint for Milestone 2 (`libCustomDsp.so`) PEQ/Crossfeed/Bypass UI.

---

## 1. UI Injection / Addon Mechanism

### How `wampy` Hooks `HgrmMediaPlayerApp`
- **Deployment**: [`installer/run.sh#L91-L106`](https://github.com/unknown321/wampy/blob/master/installer/run.sh#L91-L106) backs up `/system/vendor/sony/plugins/platforms/libqeglfs.so` to `libqeglfs.so_vendor` and installs `wampy`'s custom `libqeglfs.so`.
- **Entry Point**: [`server/armv5-unknown-linux-gnueabihf/qeglfshooks_mt8590.cpp#L47-L58`](https://github.com/unknown321/wampy/blob/master/server/armv5-unknown-linux-gnueabihf/qeglfshooks_mt8590.cpp#L47-L58) calls `Start()` inside `QEglFSmt8590Hooks::createNativeWindow()`, spawning a detached `WampyServer::Serve()` thread.
- **Live QML / `QObject` Tree Introspection**: `Controller::Initialize()` grabs `getWindow()` and `qmlContext(window)`, evaluates QML root JS expressions (`"swipeItem"`, `"gridArea"`, `"popupParent"`), and traverses `childItems()` to bind Sony's internal ViewModels.
- **Window Hiding / Switching**: `Controller::Hide()` and `Controller::Show()` invoke `QMetaObject::invokeMethod(FrameWork, "hide", Qt::QueuedConnection)` / `"show"`, releasing/reclaiming the Mali framebuffer cleanly without killing `HgrmMediaPlayerApp`.

### Standalone ImGui UI Process
- **Boot Service**: [`installer/init.wampy.rc#L4-L11`](https://github.com/unknown321/wampy/blob/master/installer/init.wampy.rc#L4-L11) launches `/system/vendor/unknown321/bin/wampy` as `root`.
- **Rendering**: Fullscreen `GLFW_PLATFORM_NULL` + EGL + OpenGL ES 2.0 context rotating the 800×480 ImGui viewport 90° to match the portrait framebuffer; sleeps 300 ms per loop while hidden.

### Where `wampy` Still Uses `LD_PRELOAD` & Binary Patches
- **`SoundServiceFw`**: `setenv LD_PRELOAD /system/vendor/unknown321/lib/libsound_service_fw.so` in `init.hagoromo.rc` intercepts `FilterChain::Create` and `*::UpdateProcCond`, plus runs a shared-memory control thread.
- **`PlayerService`**: Preloads `libdmp_feature.so` to unlock `IsFeaturedAtrac()`.

---

## 2. Qt5 / Toolchain / ABI Strategy

`wampy` separates compilers strictly by C++ standard library ABI:
- **`wampy` (ImGui UI) & `libqeglfs.so` (Qt 5.3.2 plugin)**: `crosstool-NG` GCC (`glibc 2.23`, `libstdc++ 6.0.20`), Cortex-A7 NEON hard-float (`-mthumb -mcpu=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard`), using Sony's GPL `Qt-5.3.2.tar.gz` and `libMali_linux.so`.
- **`pstserver`, `libsound_service_fw.so`, `libdmp_feature.so`**: **Clang 7 + LLVM `libc++` + `lcxxrt`** (`-target arm-linux-gnueabihf -std=c++11 -stdlib=libc++ -lcxxrt`) because Sony's `libSoundServiceFw.so` / `libDmpConfig.so` / `libBtTransmitterService.so` use `std::__1::` (`libc++`).

---

## 3. Direct Applicability to Our NW-A40 Project

### A. Simplifying v2.21 Live Bluetooth Information UI (`v221_bt_plugin.cpp`)
1. **Hidden ABI Trap**: `v221_bt_plugin.cpp` mixes Qt5 (`libstdc++`) and `libBtTransmitterService.so` (`libc++` `std::__1::string`/`vector`) in one translation unit.
2. **Zero-Qt-SDK Alternative (`pstserver` Pattern)**:
   - Run a tiny standalone `clang++ -stdlib=libc++` helper that calls `BtTransmitterServiceClient` (`GetAvSrcConnectionStatus` / `GetConnectInformation` / `GetSoundStatus`) and writes `/tmp/v221_bt_info.json` every 1 s.
   - Update our patched `BtInfomation.qml` to poll `file:///tmp/v221_bt_info.json` via `XMLHttpRequest` on a QML `Timer {}` instead of `import V221Bt 1.0`.
   - Eliminates both the Sony Qt 5.3.2 ARM SDK requirement and the `libstdc++`/`libc++` ABI collision.

### B. Milestone 2 (`libCustomDsp.so`) Preset / PEQ / Crossfeed / Bypass UI
- Adopt `wampy`'s minimal `libqeglfs.so` `QWindow::hide()/show()` hook + standalone Dear ImGui/GLESv2 companion binary reading/writing `/WALKMAN/DSP/custom_dsp.ini`, preserving 100% of Sony's native UI while exposing full 800×480 touch controls for PEQ, AutoEQ presets, bs2b Crossfeed, Balance, ReplayGain, and Bypass.

### C. `wampy` (Addon / Overlay) vs `superwilso/Cinder` (Full UI Replacement)
- **`wampy` pattern** preserves 100% of Sony's stock UI (BT, USB DAC, MQA, DSD, playlists) and has far lower maintenance cost than reimplementing the full Walkman UI in Rust like `Cinder`.
- **`Cinder` pattern** contributes verified Sony IPC ABIs (`EffectCtrlDmp`, `BtTransmitterServiceClient`, `cinder-hagowrap` per-service `LD_PRELOAD`, and CXD3778GF hardware EQ `/proc/icx_audio_cxd3778gf_data/tct`).
- **Best combination for NW-A40**: Use `Cinder`'s `cinder-hagowrap` + verified Sony service ABIs for backend/DSP integration, and `wampy`'s `pstserver` JSON bridge + ImGui overlay pattern for UI extensions.
