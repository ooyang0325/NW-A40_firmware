# Sony NW-A40 Custom DSP & Firmware Enhancement Suite

[![CI/CD](https://github.com/ooyang0325/NW-A40_firmware/actions/workflows/ci.yml/badge.svg)](https://github.com/ooyang0325/NW-A40_firmware/actions/workflows/ci.yml)
[![Target](https://img.shields.io/badge/Target-Sony%20NW--A40%20(MT8590%20ARMv7--hf)-blue)](#target-hardware)
[![ABI](https://img.shields.io/badge/ABI-Linux%203.10.26%20%7C%20glibc%202.15%20%7C%20NEON-green)](#architecture)
[![Zero Proprietary Binaries](https://img.shields.io/badge/Repo%20Policy-100%25%20Open--Source%20%7C%20Zero%20Sony%20Binaries-orange)](#legal--open-source-compliance)

針對 **Sony NW-A40（MrWalkman A50-port 韌體）** 打造的開源原生音訊 DSP 引擎、觸控 UI 整合、系統效能優化與安全自動化部署工具集。

> **核心特色**：原生 C99 ARMv7-hf NEON **64-bit Biquad 參數等化器（AutoEQ 16 段）**、**bs2b Crossfeed**、**ReplayGain**、**50 ms 無縫 Crossfade**、**Bit-Perfect 直通保護**、**原廠 Walkman 介面內建觸控設定頁與播放頁一鍵 Bypass**，以及 **三層防磚安全回滾機制**。

---

## 目錄

- [核心功能總覽](#核心功能總覽)
- [系統架構與音訊鏈路](#系統架構與音訊鏈路)
- [實機量化效能基準（v2.11 A/B）](#實機量化效能基準v211-ab)
- [里程碑藍圖（Roadmap）](#里程碑藍圖roadmap)
- [快速安裝與防磚回滾](#快速安裝與防磚回滾)
- [Custom DSP 設定與 AutoEQ Presets](#custom-dsp-設定與-autoeq-presets)
- [安全 GitHub Actions CI/CD 與釋出流程](#安全-github-actions-cicd-與釋出流程)
- [專案結構與深度研究報告](#專案結構與深度研究報告)
- [Target Hardware](#target-hardware)
- [Legal & Open-Source Compliance](#legal--open-source-compliance)

---

## 核心功能總覽

| 模組 | 亮點功能 | 狀態 |
| :--- | :--- | :---: |
| **原生 NEON DSP 引擎 (`libCustomDsp.so`)** | 16 段 64-bit Biquad PEQ（`PK`/`LSC`/`HSC`/`LP`/`HP`）、AutoEQ `.txt` 解析與多組耳機 Preset 一鍵切換、Auto-Preamp、bs2b Crossfeed、ReplayGain（FLAC/ID3v2/Ogg/M4A）、L/R 平衡、0 dBFS 以下零失真立體聲包絡 Limiter、50 ms Crossfade、Unity/Bypass **Bit-Perfect 直通** | ✅ 實機驗證 |
| **原廠 Walkman 原生觸控 UI** | 免 Qt5 ARM SDK！直接在原廠「音效設定」新增全螢幕觸控 **Custom DSP 設定頁**，並於播放頁（標準／簡易模式）提供 **一鍵 `DSP/BYP` 快速開關**，250 ms 即時熱重載 | ✅ 完成整合 |
| **藍牙音效與 LDAC HQ (`v2.20` / `v2.21`)** | 藍牙音訊 DSP 支援、修正 LDAC HQ（`0` = 990 kbps）品質表與 13 語系 UI 標籤、`BtInfomation.qml` 連線資訊增強 | ✅ 完成 |
| **系統效能調校 (`v2.11`)** | `deadline` I/O + 512 KB read-ahead、CPU Hotplug / CFS `nice` 隔離、Mali debug 關閉、QSG Atlas 1024×1024 | ✅ 實機實測 |
| **三層防磚安全保護** | 安裝前 `LD_BIND_NOW=1` + 實機單元測試預驗、按服務隔離 `LD_PRELOAD`（僅注入 `SoundServiceFw`）、原子 3-strike `bootcount` 自動降級、`/contents/custom_dsp_off` 免 ADB 緊急開關、一鍵 `--rollback` 還原 `.real` 備份與版本號 | ✅ 完成 |

---

## 系統架構與音訊鏈路

### 1. 服務隔離與 QML UI 互動架構

```mermaid
flowchart LR
    subgraph UI["HgrmMediaPlayerApp (UID 100 / 無 LD_PRELOAD)"]
        A["音效設定\nCustom DSP 觸控面板"]
        B["播放頁頂部列\nDSP / BYP 一鍵開關"]
    end

    subgraph Storage["設定與耳機 Preset"]
        INI["custom_dsp.ini\n(/contents/WALKMAN/DSP/ 或 /data/custom_dsp/)"]
        TXT["AutoEQ *.txt Presets\n(/tmp/custom_dsp_presets.txt 清單)"]
    end

    subgraph Guard["hagodaemon_dsp_wrapper.sh (防磚閘道)"]
        BC["原子 3-Strike bootcount\n+ /contents/custom_dsp_off 緊急開關"]
    end

    subgraph Audio["SoundServiceFw (UID 100 / 獨立注入 LD_PRELOAD)"]
        HOOK["libCustomDspHook.so\n(延遲載入 libasound.so + ALSA_0.9.0rc4)"]
        DSP["libCustomDsp.so\n(ARMv7-hf NEON / 250ms 熱重載)"]
    end

    subgraph HW["硬體輸出"]
        ALSA["libasound.so\n(S32_LE / 176.4kHz)"]
        DAC["CXD3778GF\nS-Master HX 3.5mm"]
    end

    A <-->|"XMLHttpRequest\nGET / PUT"| INI
    B <-->|"切換 bypass=on/off"| INI
    A -->|"讀取 Preset 清單"| TXT
    BC -->|"僅對 SoundServiceFw 注入"| HOOK
    INI -->|"250ms 輪詢熱重載"| DSP
    DSP -->|"掃描 *.txt"| TXT
    HOOK --> DSP --> ALSA --> DAC
```

### 2. DSP 音訊處理管線（Zero-Distortion & Bit-Perfect）

```mermaid
flowchart LR
    IN["ALSA PCM 輸入\n(S16 / S24_3LE / S32_LE)"] --> CHK{"Bypass ON 或\n所有階段為 Unity?"}
    CHK -- "是（直通）" --> BP["memmove()\n100% Bit-Perfect 直通"]
    CHK -- "否（處理）" --> DBL["轉 64-bit double"]
    DBL --> PEQ["16 段 64-bit Biquad PEQ\n(DF-II Transposed / RBJ Q)"]
    PEQ --> PRE["Auto-Preamp\n+ Manual Preamp"]
    PRE --> BS2B["bs2b Crossfeed\n(Default / Chu Moy / Jan Meier)"]
    BS2B --> RG["ReplayGain\n+ L/R Balance"]
    RG --> LIM["立體聲包絡 Limiter\n(<= 0 dBFS 為 0.0000% THD)"]
    LIM --> XF["50 ms 平滑 Crossfade"]
    XF --> OUT["PCM 輸出\n(Hard Clamp Guard)"]
    BP --> OUT
```

---

## 實機量化效能基準（v2.11 A/B）

在 NW-A40 實機透過 `tools/firmware_analysis/benchmark_v211_2phase.py` 進行兩階段同機 A/B 實測（完整原始數據見 [`benchmark_v211_results.json`](tools/firmware_analysis/benchmark_v211_results.json)）：

| 測試項目 | Baseline (v2.10) | Optimized (v2.11) | 實測改善 |
| :--- | :---: | :---: | :---: |
| **eMMC 64 MB 連續讀取吞吐量** | `115.95 MB/s` (552 ms) | **`153.12 MB/s`** (418 ms) | **+32.1%**（耗時 `-24.3%`） |
| **microSD 32 MB 連續讀取吞吐量** | `20.90 MB/s` (1533 ms) | **`26.90 MB/s`** (1190 ms) | **+28.7%**（耗時 `-22.4%`） |
| **App + Qt5 29 MB 冷載入時間** | `316 ms` | **`260 ms`** | **-17.7%** |
| **2× CPU 競爭下前景完成時間** | Baseline | Optimized | **-50.0%**（排程等待 `-52.2%`、抖動 `-87.6%`） |

---

## 里程碑藍圖（Roadmap）

- [x] **v2.11 — 系統與 I/O 效能調校**：eMMC/SD 吞吐、冷啟動與 CPU 排程抖動全面優化並實機量化。
- [x] **Milestone 1 (`v2.20` / `v2.21`) — 藍牙音效與 LDAC HQ UI**：藍牙 DSP、LDAC HQ 990 kbps 品質表修正、13 語系標籤與藍牙資訊頁修補。
- [x] **Milestone 2 (`v2.30`) — 原生 ARMv7 NEON Custom DSP + 原廠 QML 觸控 UI**：16 段 AutoEQ PEQ、bs2b、ReplayGain、Bit-Perfect 鏈路、原生觸控面板、版本號更新與安全釋出流水線。
- [ ] **Milestone 3 (`v2.40`) — `libsoxr` 升頻與旗艦調音**：整合 `libsoxr` 高精度重取樣與 WM1 調音研究（CXD3778GF 3.5mm Native DSD 因類比 LPF/DC 安全性未經驗證，預設維持關閉）。
- [ ] **Milestone 4 (`v2.50`) — 延伸音訊能力**：本機 Opus/Ogg 解碼原型與 **USB-Audio-to-BT-Transmitter + DSP（Path B 原生橋接）**。

---

## 快速安裝與防磚回滾

### 前置需求
- 已啟用 ADB 連線的 Sony NW-A40（MrWalkman A50-port 韌體）
- Windows / Linux / macOS 電腦（安裝 Python 3.9+ 與 Android Platform Tools `adb`）

### 一鍵安裝、查詢狀態與回滾

```powershell
# 1. 安裝 v2.30（自動執行 Pre-flight 型號/空間/LD_BIND_NOW=1 預驗、備份 .real、更新版本號並保留既有 INI）
python tools\firmware_analysis\m2_integration\deploy_m2_adb.py --install

# 2. 重開機 NW-A40 後，檢查即時載入狀態與版本號
python tools\firmware_analysis\m2_integration\deploy_m2_adb.py --status

# 3. 完整回滾至安裝前原廠狀態（還原 hagodaemon.real、HgrmMediaPlayerApp.real 與原版本號）
python tools\firmware_analysis\m2_integration\deploy_m2_adb.py --rollback
```

> **Windows 使用者**：可直接從 GitHub Release 下載 Portable ZIP，雙擊 `install_custom_dsp.bat`、`status_custom_dsp.bat` 或 `rollback_custom_dsp.bat`。

### 免 ADB 緊急救援開關
若需在未接電腦時立即停用 Custom DSP：
1. 以 USB 傳輸線接上電腦（MSC 磁碟模式）。
2. 在 Walkman 內建空間根目錄建立空檔案 `custom_dsp_off`（裝置端路徑 `/contents/custom_dsp_off`）。
3. 重開機即會完全跳過 `LD_PRELOAD` 並以純原廠模式啟動。

---

## Custom DSP 設定與 AutoEQ Presets

設定檔優先讀取 `/contents/WALKMAN/DSP/custom_dsp.ini`（接上電腦時顯示為 `D:\WALKMAN\DSP\custom_dsp.ini`），未掛載時自動降級讀取 `/data/custom_dsp/custom_dsp.ini`。

### 支援一鍵切換多組 AutoEQ `.txt` 耳機檔
只需將從 [AutoEq](https://github.com/jaakkopasanen/AutoEq) 下載的 Parametric EQ `.txt` 檔（例如 `Sony_IER-M9.txt`、`Sennheiser_HD600.txt`）直接放入 `D:\WALKMAN\DSP\`，即可在 Walkman 的 **音效設定 → Custom DSP** 觸控介面中一鍵切換耳機，250 ms 內生效！

```ini
[DSP]
bypass=off
eq=on
preset=Sony_IER-M9.txt
auto_preamp=on
manual_preamp=0.0
balance=0.0
limiter=off
crossfeed=default
replaygain=track
prevent_clipping=on
fallback_gain=0.0
```

---

## 安全 GitHub Actions CI/CD 與釋出流程

本儲存庫採用嚴格的零專有檔案與供應鏈強化流程（詳見 [`.github/workflows/ci.yml`](.github/workflows/ci.yml) 與 [`.github/workflows/release.yml`](.github/workflows/release.yml)）：

```mermaid
flowchart LR
    TAG["Tag Push (v*) /\nManual Dry-Run"] --> B1["build-dsp-armv7\nC99 -Werror + ARMv7 NEON\n+ verify_arm_abi.py (GLIBC<=2.15)"]
    TAG --> B2["test-installer-tools\npy_compile + unittest\n+ QML Patcher 測試"]
    B1 --> PKG["package-and-leak-scan\n封裝 Win ZIP / Linux TAR.GZ\n+ release_leak_scan.py 掃描"]
    B2 --> PKG
    PKG --> GATE{"GitHub Environment:\nrelease 人工核准"}
    GATE --> REL["publish-release\nSHA256SUMS 複驗\n+ SLSA Provenance Attestation\n+ GitHub Release"]
```

- **Action SHA Pinning**：所有外部 Action 鎖定 40 字元 Commit SHA，並透過 Dependabot 自動維護。
- **Pre-release Leak Scanner**：自動阻斷任何 Sony 專有副檔名（`.UPG`/`.img`/`.ko`/`.exe`）、檔名、ELF 特徵字串（`pst::services` / `Sony Corporation`）或白名單外超過 1 MB 的檔案。
- **SLSA Build Provenance**：透過 `actions/attest-build-provenance` 為每個釋出封裝產生可驗證的建置來源證明（可用 `gh attestation verify` 驗證）。

---

## 專案結構與深度研究報告

```text
NW-A40_firmware/
├── .github/workflows/               # CI 與安全 Release 管線
├── tools/
│   ├── custom_dsp/                  # 純 C99 ARMv7-hf NEON DSP 引擎、glibc 2.15 stubs、單元測試與 ABI 守門員
│   └── firmware_analysis/
│       ├── m2_integration/          # 原生 QML UI、Qt RCC 修補器、防磚 wrapper、ADB 部署與 Leak Scanner
│       ├── m1_bt_dsp/               # Milestone 1：藍牙音效與編碼修補器
│       ├── m1_v221_ui_bt/           # v2.21：LDAC HQ 990 kbps 修正與 13 語系 UI 修補器
│       ├── m3_dsd_flagship/         # Milestone 3：CXD3778GF DSD 安全性、WM1 調音與 libsoxr 研究
│       ├── m4_codecs/               # Milestone 4：Opus/Ogg 與 Vendor BT Codec 可行性研究
│       ├── usb_to_bt_tx/            # USB-Audio-to-BT-Transmitter + DSP (Path B) 研究
│       ├── kernel_upgrade_study/    # Linux 3.10.26 核心升級可行性與 24 個 .ko 模組盤點
│       ├── cinder_reference/        # superwilso/Cinder 架構分析
│       ├── wampy_reference/         # unknown321/wampy 架構分析
│       └── community_references/    # farukuruc/Patchman 與 zhangboyang/llusbdac 架構分析
```

---

## Target Hardware

| 項目 | 規格 |
| :--- | :--- |
| **裝置** | Sony Walkman NW-A40（MrWalkman A50-port 韌體） |
| **SoC / CPU** | MediaTek MT8590（雙核 ARM Cortex-A7 @ 1.3 GHz，ARMv7-hf `neon`/`vfpv3`/`vfpv4`） |
| **DAC / 擴大晶片** | Sony CXD3778GF S-Master HX |
| **藍牙晶片** | MediaTek MT6625L（Bluetooth 4.2，支援 LDAC / aptX HD / aptX / AAC / SBC） |
| **OS / ABI** | Linux 3.10.26 SMP PREEMPT、**glibc 2.15**（`libpthread.so.0` / `libdl.so.2` / `librt.so.1` 與 `libc.so.6` 分離） |

---

## Legal & Open-Source Compliance

- 本儲存庫**僅包含 100% 原創開源程式碼、修補腳本、QML 介面、測試與技術研究文件**。
- 本儲存庫與所有 GitHub Releases **絕不包含亦不散佈任何 Sony 專有韌體映像、`.UPG`、系統二進位檔或第三方受版權保護之檔案**。
- 本專案與 Sony Corporation 無任何關聯；刷機與系統修改具有風險，請先備份個人資料並善用內建的 Pre-flight 檢查與一鍵 `--rollback` 機制。
