# Walkman 系統 Docker Container 化作為 CI 測試平台之可行性研究

## 1. 研究目的與結論摘要

本研究評估將 Sony Walkman（NW-A40 / A50 Port）完整系統直接打包為 Docker Container，並於 CI Pipeline 中啟動整套系統執行自動化測試的可行性。

### 結論

* **直接將整套 Walkman 系統原封不動打包成 Docker Container 開機執行：不可行。**
  Docker Container 與宿主機（CI Runner）共用 Linux Kernel，無法載入 Walkman 專用的 Linux `3.10.26` ARMv7 核心模組、缺少 `/dev/binder` 與 Sony/MediaTek 專有硬體裝置節點，且 Android `init` 開機流程在無實機硬體的情況下無法完成初始化。
* **採分層測試架構（Docker + `qemu-arm-static` + 開源 Sysroot / 服務層 Shim + 實機 ADB HIL）：高度可行。**
  將測試拆分為「ARMv7-hf Userspace Sysroot 測試」、「單一服務 / UI 元件 Shim 測試」與「Self-hosted Runner + ADB 實機驗證」，即可在維持高自動化覆蓋率的同時，有效驗證上機後的實際行為。

---

## 2. Walkman 系統架構現況分析

根據本專案 `extracted/mrw_a50_port/` 的系統映像分析，Walkman 並非單純的標準 Linux發行版，也不是完整執行 Dalvik/ART 的標準 Android，而是 **Android Init + glibc ARMv7-hf Userspace** 的混合系統：

| 層級 | 實際組成 | 專案內對應依據 |
| :--- | :--- | :--- |
| **硬體平台** | MediaTek MT8590（雙核 Cortex-A7 ARMv7-a, NEON-vfpv4, hard-float）＋ Mali-450 MP GPU ＋ Sony CXD3778GF DAC/DNC | `rootfs_system/build.prop` (`ro.board.platform=mt8590`)、`HANDOFF.md` |
| **Kernel** | 客製化 Linux `3.10.26 SMP preempt mod_unload ARMv7` | `rootfs_system/lib/modules/icx_nvp_emmc.ko` (`vermagic`) |
| **Init / 開機** | Android 5.0 `/init`、`ueventd`、`logwrapper`、`setprop`/`getprop` | `boot_unpacked/ramdisk/init.rc`、`init.project.rc`、`init.hagoromo.rc` |
| **Userspace C/C++ Runtime** | **glibc**（`GLIBC_2.4` 相容）、`ld-linux-armhf.so.3`、`libstdc++.so.6.0.20` | `boot_unpacked/ramdisk/lib/`、`tools/custom_dsp/tests/verify_arm_abi.py` |
| **中介層 (Middleware)** | Sony Hagoromo 服務框架（`hagodaemon` 啟動 28 組服務） | `init.hagoromo.rc`、`rootfs_system/vendor/sony/bin/hagodaemons.sh` |
| **IPC 通訊** | `libpstcore.so` 透過 `/dev/binder` 與 `/dev/log/main`、`/dev/log/system` | `rootfs_system/vendor/sony/lib/libpstcore.so` |
| **UI 應用** | `HgrmMediaPlayerApp`（Qt5 Quick2 / QML 透過 `eglfs` 直接渲染至 `/dev/mali`） | `init.hagoromo.rc`、`rootfs_system/vendor/sony/bin/HgrmMediaPlayerApp` |

---

## 3. 為何無法直接以 Docker Container 完整執行整套系統？

### 3.1 Docker 共用 Host Kernel，無法載入專有 `.ko` 驅動
Docker Container 沒有獨立的核心，必須共用 CI Runner 的核心（例如 GitHub Actions `ubuntu-latest` 的 x86_64 Linux 6.x 核心）。

Walkman 開機腳本 `/system/bin/load_sony_driver_early` 與 `/system/bin/load_sony_driver` 會強制透過 `insmod` 載入 `rootfs_system/lib/modules/` 下的 12 個專有核心模組（皆編譯自 `3.10.26 ARMv7`）：
* `icx_nvp_emmc.ko`（Sony NVP 非揮發性參數，提供 `/dev/icx_nvp/*`）
* `cxd3778gf_dnc_core.ko`（Sony DAC 與數位降噪晶片驅動）
* `wm_key.ko`、`icx_carddet.ko`、`icx_usbconn.ko`、`icx_usbscsi.ko`
* `mtk_wmt_detect.ko`、`mtk_stp_wmt_soc.ko`、`mtk_stp_bt_soc.ko`、`radio-si4708icx.ko`、`lcd.ko`、`gspca_main.ko`

這些模組在標準 CI Linux Host Kernel 上無法載入，進而導致 `nvpflag`、`dacdat` 與後續所有服務初始化失敗。

### 3.2 IPC 核心 `libpstcore.so` 強依賴 `/dev/binder`
`hagodaemon` 啟動的 28 個核心服務（包含 `SoundServiceFw`、`OneTrackPlayerService`、`MediaStoreService`、`PowerService`、`VolumeServiceFw`、`BtCommonService` 等）皆依賴 `libpstcore.so`，而該函式庫直接開啟 `/dev/binder` 進行跨行程通訊。
* 標準 GitHub-hosted Runner 預設未提供 `/dev/binder` 裝置節點，且無法隨意載入未簽章核心模組。
* 即使 Host 端載入 `binder_linux`，透過 `qemu-arm-static` 從 32-bit ARMv7 userspace 對 64-bit x86_64 kernel 呼叫 Binder `ioctl` 亦存在結構體對齊與 ABI 相容性風險。

### 3.3 大量硬體裝置節點與 `sysfs` 路徑依賴
開機與運行期間各元件會直接讀寫實機硬體路徑（在一般 Docker 中皆不存在）：
* **開機與分區掛載**：`init.rc` 依賴掛載 `/emmc@android`、`/emmc@contents`（含 `fsck_msdos`），並執行 `wait /dev/icx_nvp/000` 後才透過 `bootswitcher.sh` 觸發 `sys.sony.bootmode=1` 啟動 `class hagoromo`。
* **音訊 HAL（`libaudiohal-adleralsa.so`）**：讀寫 `/sys/module/snd_soc_cxd3778gf/parameters/timed_mute_ms`、`/sys/devices/system/cpu/cpu0/cpufreq/scaling_min_freq`、`/sys/power/dpidle_state`。
* **電源與背光（`libPowerService.so` / `libDisplayService.so`）**：讀寫 `/sys/class/power_supply/battery/*`、`/sys/class/leds/lcd-backlight/brightness`、`/sys/devices/platform/icx_pm_helper/boot_powerkey`。
* **介面與 GPU**：`HgrmMediaPlayerApp` 依賴 Qt `eglfs` 與 `/dev/mali`；`libWMPortService.so` 依賴 `/dev/icx_cradle`、`/dev/ttyMT1`、`/dev/uinput`。

### 3.4 CPU 架構與即時排程 / USB 時序差異
x86_64 CI Runner 需透過 `qemu-user`（`binfmt_misc`）轉譯執行 ARMv7-hf 指令，無法真實重現雙核 Cortex-A7 的即時排程（例如 `SoundServiceFw` 的 `nice=-15`）與 USB DAC / ALSA 緩衝區競爭條件（例如 `HANDOFF.md` 中記錄的 `UsbAudioPlayerInhal.cc:412 snd_pcm_avail: Broken pipe` 問題）。

---

## 4. 可行的 CI 測試分層架構建議

為兼顧「在 CI Pipeline 自動化執行」與「確保上機行為符合預期」，建議採用以下三層測試架構：

### Layer 1：ARMv7-hf Sysroot 容器測試（最推薦，可直接落地於 GitHub Actions）

CI 在 C99 Host 單元測試、ARMv7-hf 交叉編譯與 `verify_arm_abi.py` 的基礎上，增加 Cortex-A7 執行測試：

* **做法**：
  * 使用 Ubuntu 的開源 ARM hard-float glibc sysroot（`/usr/arm-linux-gnueabihf`）與 `qemu-arm-static`，不使用任何 Walkman 韌體擷取物。
  * 以 `qemu-arm-static -cpu cortex-a7 -L /usr/arm-linux-gnueabihf` 執行 ARMv7-hf 測試程式及靜態 `logwrapper`。
  * 透過 `LD_BIND_NOW=1`、`LD_PRELOAD` 與專案自行編寫的 mock 函式庫，驗證開源 DSP 與 shim 的符號解析與資料流。
* **可確保的項目**：
  * 真實 ARMv7-a + NEON 指令運算結果正確性（例如 PCM/WAV Golden 輸出比對）。
  * 透過開源 `ld-linux-armhf.so.3` 即時解析 ARM glibc 符號；另以 ELF 檢查限制出貨二進位檔的 GLIBC 版本需求為 `GLIBC_2.4`。新版 glibc 執行成功不能取代實機舊版 loader 的驗證。

### Layer 2：元件 / 單一服務層級整合測試（Docker + Mock `/dev` & `/sys`）

以自製測試載具獨立驗證 UI 語法、Wrapper 與音訊元件，不啟動 Sony 服務：

* **做法**：
  * **UI 層**：使用測試驗證 Qt 5.6 / ES5 語法限制與設定更新行為。獨立開源 Qt `offscreen` 渲染驗證可作為後續工作。
  * **音訊層**：以測試程式載入 `RTLD_LOCAL` 的 ARM ALSA、ConnMgr、BtMw 與 SoundService mock，驗證實際 preload shim 的轉送與遙測。
  * **系統狀態**：以 `CUSTOM_DSP_ROOT` 假根目錄執行 shell wrapper 測試，不需掛載實機分區或裝置節點。
* **限制**：若測試範圍需要多個 `hagodaemon` 服務透過 `/dev/binder` 跨行程連動，維護成本會急劇上升，不建議在一般 Cloud CI 硬模擬完整服務群。

### Layer 3：實機自動化驗證（Self-hosted Runner + ADB HIL）

針對高度依賴硬體暫存器、核心驅動、即時排程與 USB 時序的功能，仍需實體裝置作為最終驗證閘門（Hardware-in-the-Loop）：

* **做法**：
  * 利用本專案已驗證的 root ADB 能力（`persist.sys.sony.icx.adb=1`），在連接實體 NW-A40 的 Self-hosted Runner 上自動執行部署與回歸測試。
* **涵蓋項目**：
  * `cxd3778gf` DAC / Direct Source / 10-Band EQ 實機音訊輸出驗證。
  * Mali-450 MP `eglfs` 渲染效能、GPU Texture Atlas（`QSG_ATLAS_*`）與觸控流暢度。
  * USB DAC（UAC）Prefill 與 ALSA HAL 緩衝區壓力測試（避免 `Broken pipe`）。
  * 完整開機流程與 `bootswitcher.sh` / `load_sony_driver` 驗證。

---

## 5. 總結與建議實施順序

| 優先順序 | 項目 | 目標 |
| :--- | :--- | :--- |
| **1（已實作）** | **Cortex-A7 QEMU + 開源 ARMv7-hf Sysroot** | 每次 PR/Push 執行實際 ARM 指令、preload 與 raw syscall 測試，並以 ELF 版本檢查守住 `GLIBC_2.4` ABI。 |
| **2（中期）** | 針對音訊管線與 UI 補齊 **PCM Golden 比對** 與 **Qt `offscreen` Smoke Test** | 在不上機的情況下攔截 DSP 演算法回歸錯誤與 QML/設定檔解析異常。 |
| **3（手動）** | **實機 ADB HIL workflow** | 驗證特定實機的 loader 與測試執行；實際音訊、Mali GPU 與 USB DAC 時序仍需上機操作。 |

## 6. Implementation / Status

| Layer | 實作與驗證範圍 |
| :--- | :--- |
| **1 — CPU / ABI** | `.github/workflows/ci.yml` 在 Ubuntu 24.04 快取 cross compiler、開源 ARM glibc、QEMU 與經 SHA-256 驗證的靜態 libsoxr 0.1.3。`tools/ci/run_armv7_emulation_tests.sh` 執行 `test_custom_dsp_arm`（NEON SRC 與 HQ/VHQ），並驗證 `logwrapper` 的 raw EABI syscall、引數、子行程 exit status（0、23）與找不到執行檔（255）。子行程使用原生 Linux `/bin` 工具，不依賴 `binfmt_misc` 或 Android logger。 |
| **2 — Service boundaries** | 同一個 QEMU script 執行 C99 `RTLD_LOCAL` mocks，檢查 ConnMgr 的 UsbDac `rules[5]` 選擇性調整、SoundService 設定/EQ、ALSA/BT PCM 轉送，以及兩份解析後的 chain JSON。M2 Python suite 另測假根目錄的服務隔離、三次開機失敗保護、Qt 5.6/ES5 面板與安裝流程。上傳 CI 產物前執行 `release_leak_scan.py`；發布流程另掃描完整 stage 和兩種壓縮檔。 |
| **3 — Physical device** | 在 GitHub Actions 手動執行 **NW-A40 Hardware-in-the-Loop**（預設分支）。需專用 Linux runner、`nw-a40-adb` 標籤、ADB 已授權且僅接一台 NW-A40，以及 GCC ARM hard-float toolchain、CMake、curl、xz、make、Python 3/pyelftools。執行 `--test-arm`（只暫存本專案自建 ARM 檔案）及 `--status`，可選 benchmark 或檢查遙測（開啟已安裝 DSP 的裝置並先播放音訊）；不安裝韌體、不從裝置擷取 Sony 二進位檔、不影響 Cloud CI。 |

### 本機執行（Docker）

從已提交的 checkout 執行下列命令。建置 context 僅包含 `tools/ci`；`git archive` 只傳送所列的專案版本控制路徑，不會掛載工作目錄或未追蹤的裝置擷取物。

```sh
docker build --platform linux/amd64 -t nw-a40-ci -f tools/ci/Dockerfile.armv7hf tools/ci
git archive HEAD tools/ci tools/custom_dsp tools/logwrapper \
  tools/firmware_analysis/m1_v221_ui_bt tools/firmware_analysis/m2_integration |
  docker run --rm -i --network none nw-a40-ci bash -ec '
    tar -xf -
    bash tools/ci/run_armv7_emulation_tests.sh --build
    python3 -B -m unittest discover -s tools/firmware_analysis/m2_integration -p "test_*.py"
  '
```

此容器不需要 `--privileged`、Sony rootfs、Binder、DAC/GPU 或 ADB。Ubuntu 基底映像以 digest 固定，APT 套件仍追蹤 24.04 的安全更新。GitHub Ubuntu runner 使用相同的 script 與 ARM sysroot 路徑，直接執行 QEMU 以避免每次重建 Docker。新版 glibc 與 QEMU 不模擬 Linux 3.10.26、實機時序或 Sony middleware；相關結果由實機層驗證。實機 runner 應限制在受信任的 workflow，勿和 PR runner 共用。
