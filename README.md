# Sony NW-A40 Custom DSP & Firmware Enhancement Suite

[![CI/CD](https://github.com/ooyang0325/NW-A40_firmware/actions/workflows/ci.yml/badge.svg)](https://github.com/ooyang0325/NW-A40_firmware/actions/workflows/ci.yml)
[![Release](https://img.shields.io/badge/Version-v2.71-gold)](#milestone-roadmap)
[![Target](https://img.shields.io/badge/Target-Sony%20NW--A40%20(MT8590%20ARMv7--hf)-blue)](#target-hardware)
[![ABI](https://img.shields.io/badge/ABI-Linux%203.10.26%20%7C%20glibc%202.15%20%7C%20NEON-green)](#system-architecture--dsp-pipeline)
[![Zero Proprietary Binaries](https://img.shields.io/badge/Repo%20Policy-100%25%20Open--Source%20%7C%20Zero%20Sony%20Binaries-orange)](#legal--open-source-compliance)

針對 **Sony NW-A40（MrWalkman A50-port 韌體）** 打造的原生 ARMv7-hf NEON 音訊 DSP 引擎、原廠 Walkman 觸控介面整合、即時系統調校與防磚自動化部署套件。

支援 **3.5mm 有線輸出**、**Bluetooth A2DP（LDAC / aptX HD / aptX / AAC / SBC）** 與 **USB DAC（16/24/32-bit PCM、DSD Bit-Perfect 直通）**，提供 16 段 64-bit Biquad 參數等化器（PEQ）、AutoEQ `.txt` 預設集、bs2b Crossfeed、ReplayGain、50 ms 無縫 Crossfade 與三層防磚安全回滾。

---

## 實機介面截圖（Sony NW-A40 v2.30 UI 展示）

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
    <td align="center" width="33%">
      <img src="docs/screenshots/04_bluetooth_info.png" width="220" alt="Bluetooth 資訊即時顯示 LDAC 96.0 kHz" />
      <br />
      <b>4. Bluetooth 即時編碼資訊</b>
      <br />
      <sub>設定 → 藍牙 → Bluetooth 資訊即時顯示 <code>已連接</code> 與 <code>LDAC 96.0 kHz / 2ch</code></sub>
    </td>
    <td align="center" width="33%">
      <img src="docs/screenshots/05_device_info_v230.png" width="220" alt="裝置資訊系統軟體版本 2.30" />
      <br />
      <b>5. 裝置資訊版本更新</b>
      <br />
      <sub>設定 → 裝置資訊系統軟體版本更新（v2.30 UI 展示畫面，v2.43 同樣顯示對應版本）</sub>
    </td>
    <td align="center" width="33%">
      <img src="docs/screenshots/07_signal_path_sysdsp_v243.png" width="220" alt="Signal Path 即時音訊鏈路與 Sony System DSP 總覽" />
      <br />
      <b>6. Signal Path 音訊鏈路總覽（v2.43）</b>
      <br />
      <sub>即時顯示輸出路徑（LDAC/有線/USB）、Sony System DSP（10-Band EQ / DSEE AI / DC Phase / Vinyl）、SRC 與 DMP-Z1 調音</sub>
    </td>
  </tr>
</table>

---

## 目錄

- [核心功能總覽](#核心功能總覽)
- [系統架構與音訊管線](#system-architecture--dsp-pipeline)
- [實機量化效能基準（v2.11 / v2.30 / v2.31 A/B）](#實機量化效能基準v211--v230--v231-ab)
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
| **原生 ARMv7-hf NEON DSP**<br>(`libCustomDsp.so` + `libCustomDspHook.so`) | • **全輸出路徑覆蓋**：3.5mm 有線（S-Master HX）+ Bluetooth A2DP（LDAC / aptX HD / aptX / AAC / SBC）+ USB DAC（16/24/32-bit PCM、DSD Bit-Perfect 直通）<br>• **高精度重取樣與運算**：16 段 64-bit Biquad PEQ（`PK` / `LSC` / `HSC` / `LP` / `HP`）、NEON `float32x2_t` 藍牙快速路徑；`SRConv_RateConvert` 支援 **ARMv7 NEON（1.59×–1.60× 加速）** 與靜態連結之 **`libsoxr 0.1.3`（HQ 20-bit / VHQ 28-bit，線性／最小相位即時熱切換）**<br>• **旗艦調音與完整工具**：獨立串聯 **WM1A / WM1Z / DMP-Z1** Sound Signature 調音級（可與 AutoEQ `.txt` 預設疊加且自動計算 `auto_preamp` 餘裕）、bs2b Crossfeed、ReplayGain（FLAC / ID3v2 / Ogg / M4A）、L/R 平衡<br>• **零失真保護**：0 dBFS 以下 0.0000% THD 立體聲峰值包絡 Limiter、50 ms 無縫 Crossfade、Unity/Bypass **Bit-Perfect 直通** | ✅ 實機驗證 |
| **原廠 Walkman 原生 QML UI**<br>（Zero Qt5 ARM SDK） | • **三處原生入口**：播放頁（標準／簡易模式）一鍵 `DSP/BYP` 微標、播放頁上滑音效調整頁 54 px 捷徑（Direct Source 開啟時仍可點按）、音效設定清單入口<br>• **Apple HIG 流暢動態與跟手觸控（v2.62）**：480×800 面板右側推入／滑出轉場（`Easing.OutQuint`/`OutCubic` + 背景遮罩）、子頁視差過渡、`UIScrollView` 橡皮筋阻尼物理（`DragAndOvershootBounds` / `6500 px/s`）、`UISwitch` 彈簧開關與分段滑動指示條<br>• **零卡頓渲染與低開銷**：`presets` / `Signal Path` 按需 `Loader` 延遲載入、`DspConfig.qml` O(1) INI 解析快取（**123× 穩態加速**）、背景 XHR 輪詢降頻至 2.5s（**-68% 主執行緒 I/O**）與 250 ms 即時熱重載 | ✅ 實機驗證 |
| **v2.21 藍牙增強** | • **LDAC HQ 990 kbps**：修正 `libBtTransmitterService.so` 與 `libBtMw.so` 品質表（`0` = 990 kbps）<br>• **13 語系 UI 與即時資訊**：修補 13 語系 `LDAC HQ 990` 標籤；`BtInfomation.qml` 非同步讀取 `/tmp/v221_bt_info.json` 即時顯示連線編碼與取樣率／聲道 | ✅ 完成整合 |
| **即時系統、記憶體減負與儲存優化**<br>(`tools/logwrapper/` + `custom_dsp_sysopt.sh` + `exfatfuse.conf`) | • **零依賴靜態 `/system/bin/logwrapper`（v2.31）**：以 `3,824 B` 純 ARM EABI `-static -nostdlib` 執行檔取代 Sony 動態版（`9,804 B`、經 `/etc/ld.so.preload` → `/lib/libc_stubs.so` 載入 12 個 `.so`），無 `PT_INTERP`、**0 `.so` 依賴**並繞過 `ld.so.preload`，於 28–29 個常駐行程省下 **5.27 MB 實體 PSS（-93.9%）**，完整保留 `/dev/log/{main,radio}` `writev`、PTY 轉發、`AID_LOG` (1003) 降權與 `-d` SIGSEGV 模式<br>• **即時排程隔離**：`SoundServiceFw` `SCHED_FIFO/50`、`btif_rxd` `SCHED_FIFO/55`、`printk=3`；`hagodaemon_dsp_wrapper.sh` 於 `BtTransmitterService` 啟動時自動將 `mtkbt` 由 `SCHED_OTHER/0` 提升至 **`SCHED_FIFO/45`**，確保藍牙重連維持即時優先權<br>• **多執行緒 exFAT**：移除 `exfatfuse.conf` `-s` 單執行緒限制（`29.4 MB/s` **+40.7%**、雙 16 MB 併發 `29.1 MB/s`） | ✅ 實機實測 |
| **三層防磚與安全釋出** | • **Pre-flight 預檢**：`LD_BIND_NOW=1` 符號驗證、`test_custom_dsp_arm` 實機單元測試與靜態 `logwrapper` 冒煙測試通過後才寫入 `/system`<br>• **服務隔離與 3-Strike 保護**：僅對 `SoundServiceFw` 與 `BtTransmitterService` 分別注入 `LD_PRELOAD`，各自維護獨立 3-strike `bootcount` 自動降級<br>• **緊急停用與一鍵回滾**：`/contents/custom_dsp_off` 免 ADB 救援開關；`--rollback` 完整還原 `.real` 二進位檔（含 `logwrapper.real`）、13 語系翻譯、`exfatfuse.conf` 與原始版本號<br>• **供應鏈安全**：SHA-pinned GitHub Actions、`release_leak_scan.py` 與 SLSA Build Provenance | ✅ 完成整合 |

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

## 實機量化效能基準（v2.11 / v2.30 / v2.31 A/B）

所有數據均於 **Sony NW-A40 實機**（MediaTek MT8590 雙核 Cortex-A7、Linux 3.10.26）執行同機 A/B 實測取得：

### 1. v2.30 / v2.31 / v2.40 音訊、重取樣、排程與記憶體 A/B 實測

| 測試項目 | Baseline (原廠動態 / 標量) | Optimized (v2.30 / v2.31 / v2.40) | 實測改善 |
| :--- | :---: | :---: | :---: |
| **`logwrapper` 常駐 `VmRSS` 總量**（28–29 行程，`v2.31`） | `29,128 KB`（12 個 `.so`） | **`464 KB`**（`16 KB`/行程，0 `.so`） | **-98.4%** |
| **`logwrapper` 實體 `PSS` 總量**（28–29 行程，`v2.31`） | `5,740 KB` | **`348 KB`** | **-93.9%**（省 **5.27 MB** 實體 RAM） |
| **`logwrapper` 私有記憶體（Private RAM）**（`v2.31`） | `5,488 KB` | **`348 KB`** | **-93.7%** |
| **`SRConv_RateConvert` NEON 升頻**（44.1→96 kHz 立體聲 23.22s，`v2.31`/`v2.40`） | `1,340.51 ms`（單核 `5.8%`） | **`842.22 ms`**（單核 `3.6%`，NEON `float32x4_t`） | **1.59× 加速**（最大絕對誤差 `5.96e-08`） |
| **`libsoxr 0.1.3` HQ 20-bit 升頻**（44.1→96 kHz 立體聲 23.22s，`v2.40`） | `1,340.51 ms`（單核 `5.8%`） | **`1,208.03 ms`**（單核 `5.2%`） | **比原廠純量快 10%**（20-bit 線性／最小相位） |
| **`libsoxr 0.1.3` VHQ 28-bit 升頻**（44.1→96 kHz 立體聲 23.22s，`v2.40`） | `1,340.51 ms`（單核 `5.8%`） | **`2,284.69 ms`**（單核 `9.8%` / 雙核 `<5%`） | 28-bit 旗艦精度輕鬆即時運行 |
| **即時排程隔離**（`SoundServiceFw` `SCHED_FIFO/50`，`v2.30`） | `SCHED_OTHER/0` | **`SCHED_FIFO/50`** | 耗時 **-33.6%**、搶佔 **-50.0%** |
| **多執行緒 `exfatfuse` 單檔讀取**（`v2.30`） | 單執行緒 (`-s`) | **多執行緒**（移除 `-s`） | **`29.4 MB/s`**（**+40.7%**） |
| **多執行緒 `exfatfuse` 併發讀取**（2×16 MB，`v2.30`） | 單執行緒 (`-s`) | **多執行緒**（移除 `-s`） | **`29.1 MB/s`** |

### 2. v2.11 系統與儲存基礎 A/B 實測

透過 `tools/firmware_analysis/benchmark_v211_2phase.py` 執行兩階段同機 A/B 實測（原始數據見 [`benchmark_v211_results.json`](tools/firmware_analysis/benchmark_v211_results.json)）：

| 測試項目 | Baseline (v2.10) | Optimized (v2.11) | 實測改善 |
| :--- | :---: | :---: | :---: |
| **eMMC 64 MB 連續讀取吞吐量** | `115.95 MB/s` (552 ms) | **`153.12 MB/s`** (418 ms) | **+32.1%**（耗時 `-24.3%`） |
| **microSD 32 MB 連續讀取吞吐量** | `20.90 MB/s` (1533 ms) | **`26.90 MB/s`** (1190 ms) | **+28.7%**（耗時 `-22.4%`） |
| **App + Qt5 29 MB 冷載入時間** | `316 ms` | **`260 ms`** | **-17.7%** |
| **2× CPU 競爭下前景完成時間** | `793.33 ms` | **`396.67 ms`** | **-50.0%**（排程等待 `-52.2%`） |

### 3. v2.62 UI FPS、Qt SceneGraph 與 Apple HIG 動態實機 A/B 實測

於實機 NW-A40（MT8590 + Mali-400 MP1、螢幕常亮 `backlight=127`）透過 `/dev/input/event1` 注入完全相同觸控軌跡，並量測 `Mali_PP_Broadcast` 實際渲染幀數、`HgrmMediaPlayer` / `QSGRenderThread` 耗時與非自願搶佔（`nvcs`）：

| 測試項目 | Baseline (`nice=-8`, `up_thr=60`) | Optimized (`nice=-12`, `up_thr=40`, `QSG_ATLAS=2048`) | 實測改善 |
| :--- | :---: | :---: | :---: |
| **Walkman 原生主介面左右滑動 ×6**（Mali PP 幀數 / 搶佔 `nvcs` / 1.3 GHz） | `189` 幀 / `325` 次 / `49.2%` | **`207` 幀 / `207` 次 / `66.9%`** | **+9.5% FPS**、搶佔 **-36.3%** |
| **Walkman 原生主介面上下滑動 ×6**（Mali PP 幀數 / GUI CPU / 搶佔 `nvcs`） | `198` 幀 / `990 ms` / `341` 次 | **`220` 幀 / `800 ms` / `103` 次** | **+11.1% FPS**、GUI **-19.2%**、搶佔 **-69.8%** |
| **Custom DSP 面板推入／Signal Path 視差切換**（各 6 次轉場） | 無動畫即時跳切 | **`138` 幀（~55–60 FPS）** / **`154` 幀（~58–60 FPS）** | 純 GPU transform 滿幀順滑 |
| **Custom DSP 面板快速慣性滑動 ×6**（`DragAndOvershootBounds`） | `StopAtBounds` / `2500 px/s` | **`202` 幀**（GUI CPU 僅 **`3.0%`**、`64.0%` @ 1.3 GHz） | 跟手橡皮筋阻尼 + 極低主執行緒負載 |
| **`DspConfig.qml` 15 鍵 INI 查詢**（10,000 次穩態 / 異動重解析） | `384.50 ms` / `368.61 ms` | **`3.13 ms` / `44.18 ms`** | **123×** / **8.3× 加速** |
| **背景主執行緒磁碟 XHR 輪詢頻率**（播放頁 / 背景入口） | `800 ms`（1.25 Hz） | **`2500 ms`（0.40 Hz）** | **-68% 主執行緒 I/O** |

---

<a id="milestone-roadmap"></a>
## 里程碑藍圖（Roadmap）

- [x] **v2.11 — 系統與儲存效能調校**：`deadline` I/O、多執行緒 exFAT、CPU 排程隔離與冷啟動優化。
- [x] **Milestone 1 (`v2.20` / `v2.21`) — 藍牙音效與 LDAC HQ 990 UI**：藍牙 DSP、LDAC HQ 990 kbps 品質表修正、13 語系標籤與即時 Bluetooth 資訊快照。
- [x] **Milestone 2 (`v2.30`) — 原生 ARMv7 NEON Custom DSP + 原廠 QML 觸控 UI**：16 段 AutoEQ PEQ、bs2b、ReplayGain、USB DAC / DSD 直通、原生 480×800 觸控面板、RT 系統調校與安全釋出流水線。
- [x] **v2.31 — 零依賴靜態 `logwrapper`、NEON `SRConv` 升頻與藍牙 RT 強化**：`3,824 B` `-static -nostdlib` `/system/bin/logwrapper`（省 `5.27 MB` PSS）、ARMv7 NEON `SRConv_RateConvert` PLT 攔截（`1.60×` 加速）、`mtkbt` 自動提升至 `SCHED_FIFO/45`。
- [x] **Milestone 3 (`v2.40` – `v2.43`) — `libsoxr` 升頻、旗艦調音、Signal Path 與 Sony 10 段 EQ 接管**：靜態整合 `libsoxr 0.1.3`（HQ 20-bit / VHQ 28-bit、線性／最小相位即時切換）、獨立串聯 WM1A / WM1Z / DMP-Z1 調音級、480×800 原生 **Signal Path** 即時音訊鏈路與 Sony System DSP 總覽面板，以及由 Custom DSP 64-bit / NEON 接管 Sony 原廠 10 段 EQ（徹底修復 `Eq10band.cc:887` 音量表缺失回退，有線／USB／藍牙全生效）。
- [x] **Milestone 4A (`v2.50` – `v2.51`) — USB DAC → BT 發射器、純 `LD_PRELOAD` 24-bit LDAC 與藍牙 AudioAnalyzer 解鎖**：
  - `v2.50`：透過 `FuncMgrServiceFw` 隔離式 `LD_PRELOAD` 掛鉤 `ConnMgrService::SetDeviceHandleRules` 與 `HgrmMediaPlayerApp` 2-byte `ToDac` 解鎖，完整串聯 **PC UAC2 輸入 → Sony System DSP → `libsoxr VHQ/HQ` → Custom DSP → LDAC HQ 990 / aptX HD / aptX / SBC**；並解鎖 USB DAC 設定選單內的藍牙設定與藍牙模式下的 `AudioAnalyzer`（電平表／頻譜／VU 表）。
  - `v2.51`：**100% 純 `LD_PRELOAD` 解鎖真 24-bit / 32-bit LDAC（`S32_LE`）**——於 `SoundServiceFw` 掛鉤 `AudioHalOutA2dpSnk::CollectOutputCapability` 宣告 `S32_LE`（4 bytes），並於 `BtTransmitterService` 掛鉤 `btmtk_a2dp_stream_data_ldac_encoder_init` 傳入 `wlength = 4`（`LDACBT_SMPL_FMT_S32`），讓 LDAC 端到端以 **64-bit Biquad DSP + 32-bit PCM** 直通 `libldacBTBC.so`（非 LDAC 編碼器自動高精度降轉 16-bit 保持相容），同步升級 **26 秒 Cortex-A7 ARMv7-hf QEMU + `RTLD_LOCAL` 服務模擬 CI**。
- [x] **Milestone 4B (`v2.60` – `v2.71`) — 本機 `.opus`/`.ogg` 24-bit Virtual-FLAC VFS、8fs SRC 顯示修正、Apple HIG 流暢 UI、24-bit LDAC 熱切換修復、USB DAC 低延遲與 macOS CoreAudio 快速切率核心修復、DC Phase 立體聲修正與 Type C 解鎖、Direct Source 穩定性與 Signal Path 冷啟動同步**：
  - `v2.71`：**Signal Path Vinyl Processor 1-based 模式顯示修正**——修正 `chain_telemetry.c` 對 `Vinylizer`（`SetParams` 與 `DmpConfig::Get/Set`）誤採 0-based `+1` 導致模式全面後移一格的問題，對齊 `libSoundServiceFw.so` 與 `HgrmMediaPlayerApp` 實際 1-based 定義（`1=Standard`、`2=Arm`、`3=Turntable`、`4=Surface`）。
  - `v2.70`：**DC Phase Linearizer 立體聲串音修正與隱藏 Type C 解鎖、Direct Source `hw:0,4` 當機修復、Signal Path 冷啟動同步與 CodeQL 安全修補**——透過 `LD_PRELOAD` 攔截 `dc_phase_linearizer_proc_CortexA7_ASM`/`reset` 改為雙聲道獨立 3 段 1 階 IIR（修復原廠把交錯立體聲當單聲道濾波造成的倍頻、低頻串音與單側直流殘留）；於 `HgrmMediaPlayerApp` 解鎖引擎內建的隱藏 **DC Phase Type C（Low / Standard / High，57.3/60 Hz）** 並以原生 Qt `ListModel` + `qsTranslate("QObject", ...)` 完整提供 13 語系選單翻譯；針對 Direct Source 使用的 `hw:0,4` 採 `64 ms / 16 ms` 低延遲上限修復 `-EIO` DMA 超時當機；掛鉤 `DmpConfig::Get/Set` 讓 Signal Path 冷啟動免重切即可同步全部 Sony System DSP 狀態，並修正 `SYS_DC` 1-based 型別顯示偏移與兩處 `snprintf` 邊界檢查。
  - `v2.69`：**macOS CoreAudio USB DAC 跨取樣率切換卡死與 3 秒延遲根治**——逆向 Linux 3.10.26 `f_uac2.c` 揪出 4 處 `p_prm.ep_enabled` 狀態機錯誤與指標越界寫入，新增開機執行期可逆核心修補工具 **`uac2_kpatch`**（嚴格驗證 `/proc/kallsyms` 與原廠機器碼後，經 cacheable `/dev/mem` + `__builtin___clear_cache` 零風險原子修補 `afunc_setup` `SET_CUR`/`GET_CUR` 與 `uac2_set_complete`，不刷寫 `boot` 分區，支援 `--check`/`--revert`）；同步於 `libUsbDeviceAudioPlayerService.so` 消除三處隱藏 100 ms 停等（`wait_avail_ms` `100→4 ms`、`f_start_ms` `100→10 ms`、PCM `snd_pcm_wait` `100→10 ms`），徹底解決 macOS 跨取樣率切換後永久無聲與 CoreAudio 綁定失敗。
  - `v2.60`：以 100% 純 `LD_PRELOAD`（獨立 `libOggOpusVfs.so`，靜態連結 ARMv7-hf `GLIBC_2.4` `libogg` / `libopus` / `libopusfile` / `libvorbis`）僅注入 `MediaStoreService PlayerService`（含獨立 3-strike `bootcount_mediaplayer` 防護與 `opus_ogg=1` 可逆開關），即時浮點解碼為 RFC 9639 **24-bit 無壓縮 VERBATIM FLAC**（完整保留 `VORBIS_COMMENT` 標籤、`METADATA_BLOCK_PICTURE` 封面、O(1) `SEEKTABLE` 即時拖拉與 per-handle `io_lock` 無縫 Gapless 播放），零 Sony 二進位修改並納入 Layer 3 Cortex-A7 QEMU 端對端 CI；同時修正 `SoundSettingHeader.qml` 層級（`z: 10`），開啟 Direct Source / ClearAudio+ 時仍可開啟 Custom DSP 面板。
  - `v2.61`：修正 `chain_telemetry.c` 在 Sony `Resampler::Configure()` 執行 8fs→4fs（`384→192 kHz` / `352.8→176.4 kHz`）降採樣時為相容底層 `SRConv` 所做的折半數值，讓 Signal Path 正確顯示真實 `384.0 kHz → 192.0 kHz` / `352.8 kHz → 176.4 kHz`。
  - `v2.62`：**全系統 UI FPS 與 Apple HIG 流暢動態優化**——擴大 Mali-400 `QSG_ATLAS` 至 `2048×2048 / 1024`（4× 面積）、提升 `HgrmMediaPlayer` / `QSGRenderThread` 至 `nice -12`、調降 MT8590 `hotplug` 升頻門檻（`up_threshold 60→40`），並於 Custom DSP QML 導入 O(1) `DspConfig` 解析快取（123× 加速）、背景輪詢降頻（-68% I/O）、`presets`/`Signal Path` 延遲 `Loader` 與 Apple HIG 風格推入／視差轉場、橡皮筋捲動阻尼與彈簧微互動（實機 A/B 實測滑動 FPS **+9.5%–11.1%**、渲染搶佔 **-36.3%–69.8%**）。
  - `v2.63`：**24-bit LDAC 開關與串流同步完整修復**——修正 `DspConfig.qml` 鍵名正則支援數字（`[a-z0-9_]+`）並自動去重重複鍵、`alsa_hook_shim.c` 改以 `bt_ldac_encoder_s32` 嚴格鎖定編碼器實際 `wlength`（杜絕播放中途切換造成 2× 加速花栗鼠音）、優先讀取已掛載之 `/contents/WALKMAN/DSP/custom_dsp.ini`，以及停用時明確回傳 `wlength=2` 克服 `global_ldac_wlength` 殘留 `4`，實現重連藍牙免重開機於 `S32_LE` ↔ `S16_LE` 間無縫切換。
  - `v2.64`：**USB DAC 與藍牙發射 352.8 / 384 kHz 解鎖**——於 `custom_dsp_sysopt.sh` 執行期寫入 `/sys/module/icx_pm_helper/parameters/icx_bid2=1` 免刷核心解鎖 `f_uac2` 內建 8 檔取樣率表（44.1–352.8/384 kHz + DSD256，全核心其餘讀取點零副作用）；維持原廠 `libSoundService.so` 176.4/192 kHz 硬體輸出上限（避免 NW-A40/A50 的 CXD3778GF 在 Direct Source 開啟時直出 352.8/384 kHz I2S 造成無聲，並由 `libsoxr VHQ` 乾淨 2:1 降採樣，升級時亦會自動還原舊版 7-byte 修補）；並於 `srconv_neon.c` 追蹤兩段式 `SingleTrackResampler`（`Pre-SRConv + Main SRConv`），讓藍牙發射（LDAC 88.2/96 kHz、aptX/SBC 44.1/48 kHz）於 Signal Path 準確顯示 `384.0 → 96.0/48.0 kHz` 與 `352.8 → 88.2/44.1 kHz`。
  - `v2.65`：**單檔一鍵安裝工具與 Release CI 重構**——新增統一入口 `oneclick_installer.py` 與 Linux/macOS 頂層 `./install.sh`，並移除使用者不需要的 CI 掃描腳本。
  - `v2.66`：**WDAC 相容簽章執行環境與免 ADB 自動啟用升級**——以 Python.org 官方數位簽章 Python 3.12 Embeddable + Google 官方簽章 ADB 取代未簽署 PyInstaller `--onefile`（徹底解決 Windows WDAC / Smart App Control `0xc0e90002` 封鎖），封裝為單一根目錄入口 `NW-A40-Installer.bat`；並整合純 Python AES-128 `NW_WM_FW.UPG` 與 Windows SCSI 觸發（`nw_upg_adb.py` + 冪等 `enable_adb_update.sh` / `restore_adb_update.sh`），讓未開 ADB 的裝置也能透過 USB MSC 一鍵自動啟用 ADB 並接續安裝。
  - `v2.67`：**修正 Direct Source 352.8 / 384 kHz 無聲與 USB DAC Hi-Res SRC 完整掛載**——經實機 `aplay -D hw:0,0` 實測證實 NW-A40 硬體／驅動端在 192 kHz 正常出聲、384 kHz 無聲，`deploy_m2_adb.py` 改為自動還原原廠 176.4/192 kHz `libSoundService.so`（同步保留 `icx_bid2=1` 解鎖 352.8/384 kHz USB DAC 16/24/32-bit 輸入）；並於 `hagodaemon_dsp_wrapper.sh` 注入 `UsbDeviceAudioPlayerService` 及於 `srconv_neon.c` 攔截 `libFuncArchUtils.so` 的 `SRConvHr_RateConvert` + 跨行程 `/tmp/custom_dsp_src.state`，讓 USB DAC 8fs→4fs 降採樣完整使用 `libsoxr VHQ` 並於 Signal Path 正確顯示 `SRC Active`。
  - `v2.68`：**USB DAC / ALSA 音畫同步低延遲優化與 DSD→PCM 352.8/384 kHz 無聲修正**——透過 `alsa_hook_shim.c` 壓低 ALSA 播放緩衝（`buffer_time ≤ 32 ms`、`period_time ≤ 8 ms`、`start_threshold ≤ 2×period_size`）與 PCM 擷取 period（`≤ 4 ms`，保留 500 ms overrun 裕度），搭配 `libUsbDeviceAudioPlayerService.so` 低延遲修補（prefill `20 ms`、`ReadThread` 停讀上限 `3.5×`、`WriteThread` `1 ms` 輪詢，含 `.real` 備份還原）及 `UsbHostConnectionService` `SCHED_FIFO/52`，將 Walkman 內部延遲由 ~210 ms 壓至 ~41–44 ms；並以 `LD_PRELOAD` 攔截 `dsdprocessrules::ResolveProcCond`，在 Direct Source 啟用時將 DSD→PCM 輸出鎖定於 NW-A40 硬體支援的 `176.4 / 192 kHz`，解決 DSD 轉 352.8/384 kHz 無聲問題。

---

## 快速開始（Quick Start）

### 前置需求
- 已啟用 ADB 的 Sony NW-A40（MrWalkman A50-port 韌體）
- Windows / Linux / macOS（Python 3.9+ 與 Android Platform Tools `adb`）

### 安裝、查詢狀態與回滾

```powershell
# 1. 安裝 v2.71（執行 Pre-flight 檢查、LD_BIND_NOW=1、實機測試與 logwrapper 冒煙測試，自動建立 .real 備份並保留既有 INI）
python tools\firmware_analysis\m2_integration\deploy_m2_adb.py --install

# 2. 重開機後，確認 SoundServiceFw / BtTransmitterService 載入狀態、LDAC HQ 與版本號
python tools\firmware_analysis\m2_integration\deploy_m2_adb.py --status

# 3. 一鍵完整回滾（還原 .real 二進位檔、13 語系翻譯、exfatfuse.conf 與原始韌體版本號）
python tools\firmware_analysis\m2_integration\deploy_m2_adb.py --rollback
```

> **Windows 一鍵安裝**：直接從 GitHub Release 下載 `NW-A40-Custom-DSP-Installer-v2.71-win-x64.zip`（內建官方數位簽章 Python 3.12 Embeddable 與 Google 官方 ADB，免裝任何相依套件且相容 WDAC / Smart App Control），解壓後以**系統管理員身分執行**根目錄唯一的 **`NW-A40-Installer.bat`** 按 `Enter` 即可一鍵安裝／更新；若裝置尚未開啟 ADB（預設原廠／剛刷完 MrWalkman 狀態），安裝程式會自動偵測 `WALKMAN` USB 儲存磁碟、產生純開源 `NW_WM_FW.UPG` 並透過 SCSI 指令重開機自動啟用 ADB 後接續安裝（亦支援隨時選 `[6]` 關閉並還原原廠 ADB 屬性）。Linux / macOS 解壓 `.tar.gz` 後執行根目錄 `./install.sh`。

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
tuning=off
resampler=neon
resampler_phase=linear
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
├── docs/screenshots/                # 實機介面截圖（v2.30 UI 展示）
└── tools/
    ├── custom_dsp/                  # C99 ARMv7-hf NEON DSP 引擎、SRConv NEON (srconv_neon.c)、glibc 2.15 stubs、單元測試與 ABI 檢查
    ├── logwrapper/                  # 零依賴靜態 ARM EABI /system/bin/logwrapper (-static -nostdlib) 與單元測試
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

