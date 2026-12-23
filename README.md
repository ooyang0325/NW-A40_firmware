# Sony NW-A40 Custom DSP & Firmware Enhancement Suite

[![CI/CD](https://github.com/ooyang0325/NW-A40_firmware/actions/workflows/ci.yml/badge.svg)](https://github.com/ooyang0325/NW-A40_firmware/actions/workflows/ci.yml)
[![Release](https://img.shields.io/badge/Version-v2.30-gold)](#milestone-roadmap)
[![Target](https://img.shields.io/badge/Target-Sony%20NW--A40%20(MT8590%20ARMv7--hf)-blue)](#target-hardware)
[![ABI](https://img.shields.io/badge/ABI-Linux%203.10.26%20%7C%20glibc%202.15%20%7C%20NEON-green)](#system-architecture--dsp-pipeline)
[![Zero Proprietary Binaries](https://img.shields.io/badge/Repo%20Policy-100%25%20Open--Source%20%7C%20Zero%20Sony%20Binaries-orange)](#legal--open-source-compliance)

針對 **Sony NW-A40（MrWalkman A50-port 韌體）** 打造的原生 ARMv7-hf NEON 音訊 DSP 引擎、原廠 Walkman 觸控介面整合、即時系統調校與防磚自動化部署套件。

支援 **3.5mm 有線輸出**、**Bluetooth A2DP（LDAC / aptX HD / aptX / AAC / SBC）** 與 **USB DAC（16/24/32-bit PCM、DSD Bit-Perfect 直通）**，提供 16 段 64-bit Biquad 參數等化器（PEQ）、AutoEQ `.txt` 預設集、bs2b Crossfeed、ReplayGain、50 ms 無縫 Crossfade 與三層防磚安全回滾。

---

## 實機介面截圖（Sony NW-A40 v2.30）

<table>
  <tr>
    <td align="center" width="33%">
      <img src="docs/screenshots/01_now_playing_dsp.png" width="220" alt="播放頁左上角原生 DSP 微標" />
      <br />
      <b>1. 播放頁原生 DSP 微標</b>
      <br />
      <sub>左上角 <code>DSP</code> 單色微標，一鍵切換 Bypass，完全不遮擋專輯封面</sub>
    </td>
    <td align="center" width="33%">
      <img src="docs/screenshots/02_swipeup_sound_dsp.png" width="220" alt="播放頁上滑音效調整頁" />
      <br />
      <b>2. 播放頁上滑音效調整</b>
      <br />
      <sub>「均衡器」與「Direct」之間內嵌 54 px <code>Custom DSP</code> 原生捷徑</sub>
    </td>
    <td align="center" width="33%">
      <img src="docs/screenshots/03_custom_dsp_panel.png" width="220" alt="Custom DSP 原生觸控面板" />
      <br />
      <b>3. Custom DSP 觸控面板</b>
      <br />
      <sub>原廠風格 480×800 面板：金色開關、PEQ、AutoEQ、bs2b、ReplayGain、Level</sub>
    </td>
  </tr>
  <tr>
    <td align="center" colspan="1">
      <img src="docs/screenshots/04_bluetooth_info.png" width="220" alt="Bluetooth 資訊即時顯示 LDAC 96.0 kHz" />
      <br />
      <b>4. Bluetooth 即時編碼資訊</b>
      <br />
      <sub>設定 → 藍牙 → Bluetooth 資訊即時顯示 <code>已連接</code> 與 <code>LDAC 96.0 kHz / 2ch</code></sub>
    </td>
    <td align="center" colspan="2">
      <img src="docs/screenshots/05_device_info_v230.png" width="220" alt="裝置資訊系統軟體版本 2.30" />
      <br />
      <b>5. 裝置資訊版本更新</b>
      <br />
      <sub>設定 → 裝置資訊系統軟體版本更新為 <code>2.30</code></sub>
    </td>
  </tr>
</table>

---

## 目錄

- [核心功能總覽](#核心功能總覽)
- [系統架構與音訊管線](#system-architecture--dsp-pipeline)
- [實機量化效能基準（v2.11 A/B）](#實機量化效能基準v211-ab)
- [里程碑藍圖（Roadmap）](#milestone-roadmap)
- [快速開始（Quick Start）](#快速開始quick-start)
- [安全 GitHub Actions CI/CD 與釋出流程](#安全-github-actions-cicd-與釋出流程)
- [專案結構](#專案結構)
- [目標硬體](#target-hardware)
- [法律與開源合規](#legal--open-source-compliance)

---

## 核心功能總覽

| 模組 | 技術規格與功能 | 狀態 |
| :--- | :--- | :---: |
| **原生 ARMv7-hf NEON DSP**<br>(`libCustomDsp.so` + `libCustomDspHook.so`) | • **全輸出路徑覆蓋**：3.5mm 有線（S-Master HX）+ Bluetooth A2DP（LDAC / aptX HD / aptX / AAC / SBC）+ USB DAC（16/24/32-bit PCM、DSD Bit-Perfect 直通）<br>• **高精度運算**：16 段 64-bit Biquad PEQ（`PK` / `LSC` / `HSC` / `LP` / `HP`）與 NEON `float32x2_t` 藍牙快速路徑<br>• **完整調音工具**：AutoEQ `.txt` 解析與切換、Auto-Preamp、bs2b Crossfeed、ReplayGain（FLAC / ID3v2 / Ogg / M4A）、L/R 平衡<br>• **零失真保護**：0 dBFS 以下 0.0000% THD 立體聲峰值包絡 Limiter、50 ms 無縫 Crossfade、Unity/Bypass **Bit-Perfect 直通** | ✅ 實機驗證 |
| **原廠 Walkman 原生 QML UI**<br>（Zero Qt5 ARM SDK） | • **三處原生入口**：播放頁（標準／簡易模式）一鍵 `DSP/BYP` 微標、播放頁上滑音效調整頁 54 px 捷徑、音效設定清單入口<br>• **480×800 全螢幕觸控面板**：金色滑動開關、非閃爍非同步 INI 寫入、`250 ms` 即時熱重載 | ✅ 完成整合 |
| **v2.21 藍牙增強** | • **LDAC HQ 990 kbps**：修正 `libBtTransmitterService.so` 與 `libBtMw.so` 品質表（`0` = 990 kbps）<br>• **13 語系 UI 與即時資訊**：修補 13 語系 `LDAC HQ 990` 標籤；`BtInfomation.qml` 非同步讀取 `/tmp/v221_bt_info.json` 即時顯示連線編碼與取樣率／聲道 | ✅ 完成整合 |
| **即時系統與儲存優化**<br>(`custom_dsp_sysopt.sh` + `exfatfuse.conf` + v2.11) | • **即時排程隔離**：`SoundServiceFw` `SCHED_FIFO/50`、`mtkbt` `SCHED_FIFO/45`、`btif_rxd` `SCHED_FIFO/55`、`printk=3`<br>• **多執行緒 exFAT**：移除 `exfatfuse.conf` `-s` 單執行緒限制（保留 `.real` 備份）<br>• **實測效能提升**：eMMC **+32.1%**、microSD **+28.7%**、冷載入 **-17.7%**、前景競爭延遲 **-50.0%** | ✅ 實機實測 |
| **三層防磚與安全釋出** | • **Pre-flight 預檢**：`LD_BIND_NOW=1` 符號驗證與 `test_custom_dsp_arm` 實機單元測試通過後才寫入 `/system`<br>• **服務隔離與 3-Strike 保護**：僅對 `SoundServiceFw` 與 `BtTransmitterService` 分別注入 `LD_PRELOAD`，各自維護獨立 3-strike `bootcount` 自動降級<br>• **緊急停用與一鍵回滾**：`/contents/custom_dsp_off` 免 ADB 救援開關；`--rollback` 完整還原 `.real` 二進位檔、13 語系翻譯、`exfatfuse.conf` 與原始版本號<br>• **供應鏈安全**：SHA-pinned GitHub Actions、`release_leak_scan.py` 與 SLSA Build Provenance | ✅ 完成整合 |

---

<a id="system-architecture--dsp-pipeline"></a>
## 系統架構與音訊管線

### 1. 服務隔離與系統架構

```mermaid
flowchart LR
    subgraph UI["HgrmMediaPlayerApp (UID 100 / 無 LD_PRELOAD)"]
        NP["播放頁頂部列\nDSP / BYP 一鍵切換"]
        SW["上滑音效調整 & 音效設定\nCustom DSP 480×800 面板"]
        BTUI["Bluetooth 資訊頁\n即時編碼 / 取樣率顯示"]
    end

    subgraph Storage["設定與即時狀態"]
        INI["custom_dsp.ini\n(/contents/WALKMAN/DSP/ 或 /data/custom_dsp/)"]
        TXT["AutoEQ *.txt Presets\n(/tmp/custom_dsp_presets.txt)"]
        BTJSON["/tmp/v221_bt_info.json\n(Codec / 採樣率 / 聲道快照)"]
    end

    subgraph Guard["hagodaemon_dsp_wrapper.sh + custom_dsp_sysopt.sh"]
        BC["獨立 3-Strike bootcount\n+ /contents/custom_dsp_off 緊急開關"]
        SYS["SCHED_FIFO/50 (SoundServiceFw)\nSCHED_FIFO/45 (mtkbt) / 55 (btif_rxd)\nprintk=3 & 多執行緒 exFAT"]
    end

    subgraph Audio["受隔離注入 LD_PRELOAD 之音訊服務"]
        SSF["SoundServiceFw\nlibCustomDspHook.so -> libCustomDsp.so"]
        BTS["BtTransmitterService\nlibCustomDspHook.so -> libCustomDsp.so"]
    end

    subgraph HW["硬體與無線輸出"]
        DAC["3.5mm CXD3778GF S-Master HX"]
        USB["USB DAC (PCM 16/24/32-bit / DSD)"]
        A2DP["Bluetooth A2DP\n(LDAC HQ 990 / aptX HD / aptX / AAC / SBC)"]
    end

    NP <-->|"XMLHttpRequest\nGET / PUT"| INI
    SW <-->|"XMLHttpRequest\nGET / PUT"| INI
    SW -->|"讀取清單"| TXT
    BTUI -->|"1.5s 非同步輪詢"| BTJSON
    BC -->|"獨立隔離注入"| SSF
    BC -->|"獨立隔離注入"| BTS
    SYS -.->|"RT 排程 & I/O 調校"| SSF
    SYS -.->|"RT 排程"| BTS
    INI -->|"250ms 熱重載"| SSF
    INI -->|"250ms 熱重載"| BTS
    BTS -->|"寫入快照"| BTJSON
    SSF --> DAC
    SSF --> USB
    BTS --> A2DP
```

### 2. DSP 音訊處理管線（Zero-Distortion & Bit-Perfect）

```mermaid
flowchart LR
    IN["音訊輸入\n(3.5mm ALSA / USB DAC / BT A2DP)"] --> DSD{"USB DSD 或\nBypass / 全 Unity?"}
    DSD -- "DSD / Bypass / Unity" --> BP["memmove()\n100% Bit-Perfect 直通"]
    DSD -- "啟用處理" --> PATH{"輸出路徑"}
    PATH -- "有線 / USB PCM" --> PEQ64["64-bit Biquad 16 段 PEQ\n(DF-II Transposed / RBJ Q)"]
    PATH -- "藍牙 A2DP" --> PEQNEON["NEON float32x2_t 快速路徑\n16 段 PEQ"]
    PEQ64 --> PRE["Auto-Preamp\n+ Manual Preamp"]
    PEQNEON --> PRE
    PRE --> BS2B["bs2b Crossfeed\n(Default / Chu Moy / Jan Meier)"]
    BS2B --> RG["ReplayGain\n+ L/R Balance"]
    RG --> LIM["立體聲峰值包絡 Limiter\n(<= 0 dBFS 為 0.0000% THD)"]
    LIM --> XF["50 ms 平滑 Crossfade"]
    XF --> OUT["PCM 輸出\n(Hard Clamp Guard)"]
    BP --> OUT
```

---

## 實機量化效能基準（v2.11 A/B）

於 NW-A40 實機透過 `tools/firmware_analysis/benchmark_v211_2phase.py` 執行兩階段同機 A/B 實測（原始數據見 [`benchmark_v211_results.json`](tools/firmware_analysis/benchmark_v211_results.json)）：

| 測試項目 | Baseline (v2.10) | Optimized (v2.11) | 實測改善 |
| :--- | :---: | :---: | :---: |
| **eMMC 64 MB 連續讀取吞吐量** | `115.95 MB/s` (552 ms) | **`153.12 MB/s`** (418 ms) | **+32.1%**（耗時 `-24.3%`） |
| **microSD 32 MB 連續讀取吞吐量** | `20.90 MB/s` (1533 ms) | **`26.90 MB/s`** (1190 ms) | **+28.7%**（耗時 `-22.4%`） |
| **App + Qt5 29 MB 冷載入時間** | `316 ms` | **`260 ms`** | **-17.7%** |
| **2× CPU 競爭下前景完成時間** | `793.33 ms` | **`396.67 ms`** | **-50.0%**（排程等待 `-52.2%`） |

---

<a id="milestone-roadmap"></a>
## 里程碑藍圖（Roadmap）

- [x] **v2.11 — 系統與儲存效能調校**：`deadline` I/O、多執行緒 exFAT、CPU 排程隔離與冷啟動優化。
- [x] **Milestone 1 (`v2.20` / `v2.21`) — 藍牙音效與 LDAC HQ 990 UI**：藍牙 DSP、LDAC HQ 990 kbps 品質表修正、13 語系標籤與即時 Bluetooth 資訊快照。
- [x] **Milestone 2 (`v2.30`) — 原生 ARMv7 NEON Custom DSP + 原廠 QML 觸控 UI**：16 段 AutoEQ PEQ、bs2b、ReplayGain、USB DAC / DSD 直通、原生 480×800 觸控面板、RT 系統調校與安全釋出流水線。
- [ ] **Milestone 3 (`v2.40`) — `libsoxr` 升頻與旗艦調音**：整合 `libsoxr` 高精度重取樣與 WM1 調音研究。
- [ ] **Milestone 4 (`v2.50`) — 延伸音訊能力**：本機 Opus/Ogg 解碼與 USB-Audio-to-BT-Transmitter + DSP（Path B 原生橋接）。

---

## 快速開始（Quick Start）

### 前置需求
- 已啟用 ADB 的 Sony NW-A40（MrWalkman A50-port 韌體）
- Windows / Linux / macOS（Python 3.9+ 與 Android Platform Tools `adb`）

### 安裝、查詢狀態與回滾

```powershell
# 1. 安裝 v2.30（執行 Pre-flight 檢查、LD_BIND_NOW=1 與實機測試，自動建立 .real 備份並保留既有 INI）
python tools\firmware_analysis\m2_integration\deploy_m2_adb.py --install

# 2. 重開機後，確認 SoundServiceFw / BtTransmitterService 載入狀態、LDAC HQ 與版本號
python tools\firmware_analysis\m2_integration\deploy_m2_adb.py --status

# 3. 一鍵完整回滾（還原 .real 二進位檔、13 語系翻譯、exfatfuse.conf 與原始韌體版本號）
python tools\firmware_analysis\m2_integration\deploy_m2_adb.py --rollback
```

> **Windows 捷徑**：從 GitHub Release 解壓 Portable ZIP 後，可直接雙擊 `tools\firmware_analysis\m2_integration\launchers\` 內的 `install_custom_dsp.bat`、`status_custom_dsp.bat` 與 `rollback_custom_dsp.bat`。

### AutoEQ `.txt` 預設集與熱重載

1. 從 [AutoEq](https://github.com/jaakkopasanen/AutoEq) 下載 Parametric EQ `.txt` 檔（例如 `Sony_IER-M9.txt`、`Sennheiser_HD600.txt`）。
2. 將 `.txt` 檔複製到 Walkman 內建空間 `WALKMAN\DSP\`（裝置端路徑 `/contents/WALKMAN/DSP/`，未掛載時讀取 `/data/custom_dsp/`）。
3. 在 Walkman 的 **音效設定 → Custom DSP**（或播放頁上滑捷徑）即可切換預設集，設定透過 `custom_dsp.ini` 於 **250 ms** 內熱重載並以 **50 ms** Crossfade 平滑過渡。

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

### 免 ADB 緊急救援開關（Emergency Kill-Switch）

1. 以 USB 傳輸線將 Walkman 連接電腦（MSC 磁碟模式）。
2. 在 Walkman 內建空間根目錄建立空檔案 `custom_dsp_off`（裝置端路徑 `/contents/custom_dsp_off`）。
3. 重開機後即跳過所有 `LD_PRELOAD` 注入，以純原廠模式啟動。

---

## 安全 GitHub Actions CI/CD 與釋出流程

本儲存庫採用零專有檔案與供應鏈強化管線（見 [`.github/workflows/ci.yml`](.github/workflows/ci.yml) 與 [`.github/workflows/release.yml`](.github/workflows/release.yml)）：

```mermaid
flowchart LR
    TAG["Tag Push (v*) /\nManual Dry-Run"] --> B1["build-dsp-armv7\nC99 -Werror + ARMv7 NEON\n+ verify_arm_abi.py (GLIBC<=2.15)"]
    TAG --> B2["test-installer-tools\npy_compile + unittest\n+ QML Patcher 測試"]
    B1 --> PKG["package-and-leak-scan\n封裝 Win ZIP / Linux TAR.GZ\n+ release_leak_scan.py 掃描"]
    B2 --> PKG
    PKG --> GATE{"GitHub Environment:\nrelease 人工核准"}
    GATE --> REL["publish-release\nSHA256SUMS 複驗\n+ SLSA Provenance Attestation\n+ GitHub Release"]
```

- **Action SHA Pinning**：所有外部 Action 鎖定 40 字元 Commit SHA，並由 Dependabot 自動更新。
- **Pre-release Leak Scanner**：`release_leak_scan.py` 自動阻斷任何 Sony 專有副檔名（`.UPG` / `.img` / `.ko` / `.exe`）、檔名、ELF 特徵字串（`pst::services` / `Sony Corporation`）或白名單外超過 1 MB 的檔案。
- **SLSA Build Provenance**：透過 `actions/attest-build-provenance` 為釋出封裝產生可驗證的建置來源證明（`gh attestation verify`）。

---

## 專案結構

```text
NW-A40_firmware/
├── .github/workflows/               # CI 與安全 Release 管線
├── docs/screenshots/                # 實機介面截圖（v2.30）
└── tools/
    ├── custom_dsp/                  # C99 ARMv7-hf NEON DSP 引擎、glibc 2.15 stubs、單元測試與 ABI 檢查
    └── firmware_analysis/
        ├── m2_integration/          # 原生 QML UI、Qt RCC 修補器、防磚 wrapper、RT sysopt、ADB 部署與 Leak Scanner
        ├── m1_bt_dsp/               # Milestone 1：藍牙音效與編碼修補器
        ├── m1_v221_ui_bt/           # v2.21：LDAC HQ 990 kbps 修正與 13 語系 UI 修補器
        ├── m3_dsd_flagship/         # Milestone 3：CXD3778GF DSD 安全性、WM1 調音與 libsoxr 研究
        ├── m4_codecs/               # Milestone 4：Opus/Ogg 與 Vendor BT Codec 可行性研究
        ├── usb_to_bt_tx/            # USB-Audio-to-BT-Transmitter + DSP (Path B) 研究
        ├── kernel_upgrade_study/    # Linux 3.10.26 核心升級可行性與 24 個 .ko 模組盤點
        ├── cinder_reference/        # superwilso/Cinder 架構分析
        ├── wampy_reference/         # unknown321/wampy 架構分析
        └── community_references/    # farukuruc/Patchman 與 zhangboyang/llusbdac 架構分析
```

---

<a id="target-hardware"></a>
## 目標硬體

| 項目 | 規格 |
| :--- | :--- |
| **裝置** | Sony Walkman NW-A40（MrWalkman A50-port 韌體） |
| **SoC / CPU** | MediaTek MT8590（雙核 ARM Cortex-A7 @ 1.3 GHz，ARMv7-hf `neon` / `vfpv3` / `vfpv4`） |
| **DAC / 擴大晶片** | Sony CXD3778GF S-Master HX |
| **藍牙晶片** | MediaTek MT6625L（Bluetooth 4.2：LDAC / aptX HD / aptX / AAC / SBC） |
| **OS / ABI** | Linux 3.10.26 SMP PREEMPT、**glibc 2.15**（`libpthread.so.0` / `libdl.so.2` / `librt.so.1` 與 `libc.so.6` 分離） |

---

<a id="legal--open-source-compliance"></a>
## 法律與開源合規

- 本儲存庫僅包含原創開源程式碼、修補腳本、QML 介面、單元測試與技術文件，不含任何 Sony 專有韌體映像、`.UPG`、系統二進位檔或第三方受版權保護檔案。
- 本專案與 Sony Corporation 無關；所有系統修改均透過本機端裝置既有二進位檔案進行修補，並提供 Pre-flight 檢查與 `--rollback` 完整還原機制。

