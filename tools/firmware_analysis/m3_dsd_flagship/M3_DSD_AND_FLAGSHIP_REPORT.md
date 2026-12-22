# Milestone 3 (v2.40): CXD3778GF DSD, WM1 tuning, and libsoxr

## Executive verdict

**Do not force Native DSD on the NW-A40 3.5 mm single-ended (SE) output in v2.40.** The shipped A50-port kernel and stock A40 kernel contain the CXD3778GF DSD codec path, separate SE and BTL jack/gain controls, and the same DSD ASoC link names as WM1 v3.02. The same `libaudiohal-adleralsa.so` is byte-identical in A50, WM1 and Walkman One; it has Native DSD capability checks and a DSD-to-PCM converter. The application layer also calls `IsFeaturedSeHpDsdNative()` and stores the result. This is strong evidence that **the A40 driver/codec path is not globally balanced-only** and that a 3.5 mm SE Native DSD path is intended at least conditionally. It is **not** proof that the exact A40 analog output network supports that path safely.

The feature function reads `persist.sys.sony.icx.sehp.dsd`; its disassembly checks that the value starts with ASCII `1` and that `property_get` returned a positive length. The default literal in both A50 and WM1 is `"001"` (first character `0`); the checked firmware config paths did not contain that property. The actual live property value, jack state, analog path selection and output waveform were not observed. The safest default is **off**. Do not patch this feature to always true, spoof a WM1 model, or copy WM1's analog tables. No analog schematic, board revision, CXD3778GF datasheet pinout/LPF specification, or bench measurement was supplied. Therefore the final physical verdict is **SE Native DSD is plausible and software-supported, but physical wiring/filter/DC safety remains unverified**. No-audio is a credible failure if the feature, jack state, DAI, or bitstream is wrong; DC offset or missing analog LPF are possible risks, not observed failures and not proved impossible. Do not use an actual headphone as the first load for an experiment.

## Evidence and reproducibility

All paths below are relative to the repository unless explicitly described as a decoded-image offset. The script is standard-library plus `dissect.extfs`, `pyelftools`, `capstone`, and `openssl` (on PATH). It does not execute target binaries or use adb. It writes only under `tools\firmware_analysis\m3_dsd_flagship\`. Its raw generated evidence is retained there for exact byte verification.

```powershell
python tools\firmware_analysis\m3_dsd_flagship\analyze_cxd3778_dsd.py kernel
python tools\firmware_analysis\m3_dsd_flagship\analyze_cxd3778_dsd.py package wm1
python tools\firmware_analysis\m3_dsd_flagship\analyze_cxd3778_dsd.py inventory
python tools\firmware_analysis\m3_dsd_flagship\analyze_cxd3778_dsd.py scan all
python tools\firmware_analysis\m3_dsd_flagship\analyze_cxd3778_dsd.py summary
python tools\firmware_analysis\m3_dsd_flagship\analyze_cxd3778_dsd.py elf all
python tools\firmware_analysis\m3_dsd_flagship\analyze_cxd3778_dsd.py disasm
python tools\firmware_analysis\m3_dsd_flagship\analyze_cxd3778_dsd.py xrefs
```

`kernel` takes A50 and stock zImages; `package wm1` decrypts the flagship archive with the WM1A key (signature verified), extracts `boot.img`/kernel, then decompresses it. The script identifies WM1A vs WM1Z from the header; this particular package matched **WM1A**. The archive is labeled NW-WM1Z/WM1A and the extracted firmware/system assets are shared; the report does not claim independent WM1Z package verification. The public Rockbox model/KAS reference is [upg.c](https://github.com/Rockbox/rockbox/blob/master/utils/nwztools/upgtools/upg.c), and the archive format is [SonyNWUPGTool](https://www.rockbox.org/wiki/SonyNWUPGTool). The package's entry 2 is `boot.img` (the update script assigns `ORDER_KERNEL_ROOTFS=2`). The stock A40 and A50 zImages are already extracted; no stock `boot.img` is rewritten.

| Artifact | Size | SHA-256 |
|---|---:|---|
| A50 `boot_unpacked\kernel` | 3,822,632 | `b95ddd6d416957c3f95bf9126feec9c1c210fc1222ebc59fbd8b8c6c374df43d` |
| Stock A40 `boot_unpacked\kernel` | 3,791,456 | `3c1031aae2b3d549b72d290ce5416126a4eaf57c4b617640315ef7ce8e9daccb` |
| WM1 `verified_upg` package entry 2, boot image | 7,041,024 | `e0ddd808cb9ab2be4fcb796d4ab3d7b5a8937165b2105371591137857362bf93` |
| WM1 extracted zImage from entry 2 | 3,698,432 | `9936e562d1141ca5da5f930841c72509786ff76f2c8367d70c88ac183577eed1` |
| Decoded A50 kernel | 12,543,376 | `71f050c3d24067ad86ad3e8ea4d4712fd723e22147e002d71107faa8cefef2ed` |
| Decoded stock kernel | 12,403,280 | `7b047a6a93da1ed3ec7e2c7b93b242c21b8b35c2a61946e59eb5084482630014` |
| Decoded WM1 kernel | 12,046,528 | `bc7adc360fc6885449c9475a009dc7c81f2d61c79547c5398f7c5a148a61ec43` |

The zImages have MediaTek `KERNEL` headers at `0x00` (magic `88 16 88 58`); ARM instructions start at `0x200`. The actual XZ stream is `0x3f14` in **all three**: `fd 37 7a 58 5a 00 00 01 69 22 de 36 ...`. The CRC32 flag is `0x01`, not `0x04`; Python XZ reports `eof=True` for all three. The earlier `0x3e2c` is the decompressor's text magic (`XZ decompressor ...`), not a second kernel stream. The incidental gzip candidates are invalid or do not have valid header flags; no LZO/LZ4/zstd magic or standalone LZMA header was found in these zImages. No FDT magic `d0 0d fe ed` was found in the raw zImages or the decoded kernels; board data is evidenced through static platform/board strings and source paths, not a recovered DTS. All three decoded kernels start `0x...` ARM code and identify themselves as Linux **3.10.26**, GCC 4.8, SMP PREEMPT; banner offsets are A50 `0x7c8050`, stock `0x7ae050`, WM1 `0x794050`. The known raw kernel VA mapping for literal pointers is `0xc0008000 + decoded offset`, corroborated by `cxd3778gf_set_icx_dsd_setting` and `cxd3778gf_get_jack_status_btl` references. The decoded file has no ELF section headers; do not treat the following string offsets as exported ELF symbol addresses.

## 1. CXD3778GF / 3.5 mm SE Native DSD

### Kernel and board comparison

Offsets in the next table are decoded-image offsets, not zImage offsets:

| String / board data | A50-port | Stock A40 v1.10 | WM1 v3.02 |
|---|---:|---:|---:|
| `cxd3778gf_init` | `0x848f04` | `0x82d07c` | `0x81138c` |
| `cxd3778gf_i2c_probe` | `0x84a244` | `0x82e3bc` | `0x812624` |
| `cxd3778gf_codec_probe` | `0x849aac` | `0x82dc24` | `0x811e8c` |
| `cxd3778gf_set_icx_dsd_setting` | `0x84a5e0` | `0x82e758` | `0x8129ac` |
| `cxd3778gf_set_icx_playback_dai_rate` | `0x84a600` | `0x82e778` | `0x8129cc` |
| `cxd3778gf_set_icx_playback_dai_format` | `0x84a648` | `0x82e7c0` | `0x812a14` |
| `cxd3778gf_get_jack_status_se` | `0x84ad18` | `0x82ee90` | `0x8130b8` |
| `cxd3778gf_get_jack_status_btl` | `0x84ad38` | `0x82eeb0` | `0x8130d8` |
| `cxd3778gf_check_jack_status_se` | `0x84ad58` | `0x82eed0` | `0x8130f8` |
| `cxd3778gf_check_jack_status_btl` | `0x84ad90` | `0x82ef08` | `0x813130` |
| `icx_audio_i2c_devs_init` | `0x7cece0` | `0x7af450` | `0x7951b8` |
| `cxd3778gf_ext_hwinit` | not found | `0x7af468` | `0x7951a0` |
| `icx_audio_cxd3778gf_data` | `0xa5cf0c` | `0xa3b73c` | `0xa00ccc` |
| `DAI_CXD3778GF_ICX` | `0xa5bc74` | `0xa3a4a4` | `0x9ffb8c` |
| `CXD3778GF_ICX_DSD` | `0xa5e474` | `0xa3cd0c` | `0xa020dc` |
| `cxd3778gf-dsd-out` | `0xa5e488` | `0xa3cd20` | `0xa020f0` |
| `dsdenc` (DAI name, not function) | `0xa5e45c` | `0xa3ccf4` | `0xa020c4` |
| `mt8590-dsdenc` | `0xa5e464` | `0xa3ccfc` | `0xa020cc` |
| `headphone smaster se gain mode` | `0xa5ba98` | `0xa3a2c8` | `0x9ff9b0` |
| `headphone smaster btl gain mode` | `0xa5bab8` | `0xa3a2e8` | `0x9ff9d0` |
| `jack mode` | `0xa5baf4` | `0xa3a324` | `0x9ffa0c` |
| `jack status se` / `jack status btl` | `0xa5bb00` / `0xa5bb10` | `0xa3a330` / `0xa3a340` | `0x9ffa18` / `0x9ffa28` |
| `output device` / `analog playback mute` | `0xa5ba48` / `0xa5b9ac` | `0xa3a278` / `0xa3a1dc` | `0x9ff960` / `0x9ff8c4` |
| `dsd timed mute` | `0xa5b9f8` | `0xa3a228` | `0x9ff910` |

Static kernel controls also include `headphone detect mode`, `headphone type`, `headphone amp`, `analog stream mute`, `fader mute sdin1/2`, `dsd remastering mute`, `clock recovery`, and `playback latency`. The 3pin/4pin/5pin/antenna strings and the explicit 3pin/4pin/5pin detect messages occur in all three. The 3pin message is a **physical jack detection path**, not proof of a native DSD analog transfer function. The A50 stock A40 difference `cxd3778gf_ext_hwinit` absent vs present is a bounded string observation only; no claim is made that A50 removed board hardware or that the corresponding platform setup is absent.

The decoded A50 and stock contain `../../../../../../kernel/sound/soc/codecs/cxd3778gf/cxd3778gf.c` near `0xa5b834` / `0xa3a064`, and `icx-machine-links.c` near `0xa5e3cf` / `0xa3cc7b`. All three expose `icx_audio_cxd3778gf_data`; nearby strings are `ovt`, `dgt`, `tct`, `ovt_dsd`, `tct_nh`, `tct_ng`, `tct_nnw500`, `tct_nnw750`, `tct_nnc31`, `tct_sg`, `tct_snw500`, `tct_snw750`, `tct_snc31`. These are named platform/analog data fields, not proof of their contents or of a board-specific filter. The `ovt_dsd` strings occur at A50 `0xa5cf80`, stock `0xa3b7b0`, WM1 `0xa00d40`.

`cxd3778gf_set_icx_dsd_setting` has two raw pointer references in each kernel: A50 `0x62e06c` and `0x880960`; stock `0x6149e0` and `0x864348`; WM1 `0x606250` and `0x846144`. The `get_jack_status_btl` references are A50 `0x631cb0` / `0x880a40`; stock `0x618624` / `0x864428`; WM1 `0x609db8` / `0x846220`. The corresponding `get_jack_status_se` refs are `0x631c38` / `0x880a3c`, `0x6185ac` / `0x864424`, `0x609d40` / `0x84621c`. The earlier reference in each pair is in executable code/literal-pool context; the later one is in a static table. The script retains nearby ARM disassembly. This confirms that the named kernel controls are referenced, but not the exact codec register writes, analog mux state, or pin mapping. Raw register/board values were not inferred from a string or from an ELF that does not exist.

### Userspace DSD gating and HAL

`libaudiohal-adleralsa.so` is SHA-256 `a5e6ba1e28dd8955ba94e47651f2ef357d6153a47337f55313a5268b0a7bfcf7`, 155,068 bytes, **identical in A50, WM1 and W1**. It imports `IsFeaturedDsd256ProcNative` (undefined dynamic import) and exports:

| HAL symbol | ELF VA (all three) | Evidence |
|---|---:|---|
| `OutputCapability::IsDsd64NativeCapable()` | `0x13015` / code `0x13014` | Checks object byte `+4 & 4`, `+8 & 8`, then bit `0x10` of `+1`; false if either prerequisite is absent. |
| `OutputCapability::IsDsd128NativeCapable()` | `0x13065` / code `0x13064` | Same prerequisites, then `+1 & 0x20`. |
| `OutputCapability::IsDsd256NativeCapable()` | `0x130b5` / code `0x130b4` | Same prerequisites, then `+1 & 0x40`. |
| `AudioHalInAdlerAlsa::SetOperationModeSingleDsd()` | `0x10271` / code `0x10270` | Defined; its existence alone does not prove an enabled output. |
| `DsdLpcmConv::Configure` / `Process` | `0x1d97d` / `0x1de59` | Both are present; a DSD-to-PCM fallback exists. |

The file also contains `jack mode` at `0x21f51`, `jack status` at `0x21fd6`, `DSD256 native out is not featured` at `0x22044`, and `featured_dsd256_native_out: %d` at `0x21e3a`. The HAL `OutputCapability` return is not a hardware proof; the object's flags and model/port-dependent setters were not live-observed.

`libDmpFeature.so` `IsFeaturedSeHpDsdNative()` is defined at A50 `0x91c5` (code `0x91c4`) and WM1/W1 `0x9219` (code `0x9218`), size `0x88`. The A50 function calls `property_get` at `0x9202` via PLT `0x7024`; WM1/W1 call it at `0x9256` via the same PLT. The key `persist.sys.sony.icx.sehp.dsd` is at A50 `0xf769` and WM1/W1 `0xf7c9`; the default literal `"001"` is at A50 `0xfd2e` and WM1/W1 `0xfd8e`. The A50 instructions at `0x9214`/`0x9220` test `property_get` return `>0` and compare the first returned byte to ASCII `0x31` (`1`); WM1/W1 do the same at `0x9268`/`0x9274`. The return is ANDed with that comparison. This is a real software feature gate, not the UI string alone.

`libSoundServiceFw.so` imports that exact feature in A50/WM1/W1. `FilterInConfig::Load()` calls it at A50 `0x10658e` (function VA `0x106541`) and WM1/W1 `0x10391e` (function VA `0x1038d1`); immediately afterward the return is stored as a byte at `r5+0x10`. The import strings are A50 `0x30b93`, WM1/W1 `0x307e9`; `dsdprocessrules::ResolveProcCond` is A50 `0xf49c9` and WM1/W1 `0xf1d69`. The user-supplied live `/proc/asound/pcm` names are consistent with the static A50 and WM1 DAI strings (`00-02 dsdenc DAI_CXD3778GF_ICX-2`, `00-03 cxd3778gf-dsd-out DAI_CXD3778GF_ICX-3`); no live procfs, mixer, or adb observation was performed here.

`HgrmMediaPlayerApp` contains `SoundServiceWrapper::Err dmpapp::SoundEffect::EnableDsdNativePlaying(bool)` at `0x3dc0f5` and `IsEnableDsdNativePlaying()` at `0x3dc140` in A50 and WM1/W1; QML-facing strings `OnDsdNativePlayingOnOffToggled` occur at `0x400847` (A50) and `0x40084c` (WM1/W1). These strings are UI/API affordances, not proof that the switch is visible on A40 or that it bypasses the feature gate.

### Physical safety and an approval-gated bench plan

* The chip/driver is demonstrably capable of a DSD setting and separate SE/BTL controls. The 3.5 mm connector's electrical routing, output amplifier/load, analog low-pass filter and DC blocking (if any) cannot be established by a shared chip name or a `jack status se` string.
* No-audio can arise from a feature/property mismatch, absent jack detection, wrong DAI/bit-depth, or a missing analog enable. No evidence establishes that merely setting the property damages hardware; equally, absence of observed failure is not a safety guarantee.
* DC offset: an incorrect DSD/PCM route, static 1-bit pattern, converter/amp state or mute sequencing could expose a load to DC or a transient. The firmware has analog mute and DSD timed mute controls, but that is not a measurement or proof of DC-free SE output. Do not claim a measured DC value.
* Analog LPF: native DSD's out-of-band energy requires an appropriate analog reconstruction/filter network. The software's `DsdLpcmConv` and `dsd remastering mute` do not establish an external LPF on the A40 3.5 mm path. Do not infer the WM1 LPF is present on A40 because the chip is shared.
* If later explicitly authorized by an owner: use a dummy load and scope/differential probe; baseline PCM, then compare muted native DSD, DSD silence, DSD64/128/256, and SE vs BTL; check output DC before connecting headphones, 20 Hz–20 kHz sine, out-of-band spectrum/LPF, pops and jack transitions. Stop and restore if DC is material, no audio, unexpected noise, or an unstable state is observed. Never perform this as an unattended adb operation. No such bench experiment was performed in this analysis.

## 2. Flagship tuning: safe candidates vs model-dependent data

`libSoundServiceFw.so`: A50 `ad2dbc8a3a7eb3c1064b7a7fd52221e1b5f23104796b934278cd4bb8a5ef2cf0` (3,347,828 bytes); WM1 and Walkman One `6cfb1d17860f7657fc5e19ddf41b03f98b33b16d230e0d15e591ade15e021d83` (3,306,868 bytes). `libEffectCtrlDmp.so`: A50 `83b1b1e87d434a0af640f1407dedf207bf10de4bea1a3c1243d61937f637f402`; WM1/W1 `d0c797c96479fb2272ffe009edbee037a747a8302557ca5a079297a4b599f45e`, both 125,020 bytes. `libDmpFeature.so`: A50 `0a23acff4c20ea4e7b3f2ec7f3d4e4b5ef6ea3686c2e2eb7490d51af496fc39c`; WM1/W1 `7308d5b355b7f3758dd46c78564646b1b04168be03ac8cba07d8b10070e514cc`. Do **not** replace either sound-service binary wholesale on the A50 base; exported features differ. In particular A50 has DSEE AI symbols such as `DseeAi::InitEffect` at `0x140a39` and `DseeAi_HP_ICX1290.bin` at `0x1972f8`; WM1/W1 sound service has DSEE HX Custom symbols such as `DseeHxCustom::InitEffect` at `0x13df09` (see `elf_evidence.txt` for the complete dynamic list) and lacks A50's `DseeAi_HP_ICX1290` string. The common `EffectCtrlDmp` has DSEE HX, DSEE AI, DSEE HX Custom, Vinylizer and DC Phase setters; exact function addresses are in `summary_evidence.txt`.

| Tuning data | A50 vs WM1 vs W1 | Verdict |
|---|---|---|
| `vinylcoeff.csv` | 173,515 bytes, SHA-256 `3817b64c64c71c7e356b4fcdf9f988a1875ddcb898cd2f7e2704b3b10fe851c6`, identical in all three | No firmware change needed; reference table only. |
| `DseeHxCustom_Mode_1.bin` to `_4.bin` | 1,536 bytes each; identical in all three | No port needed. |
| `DseeHxCustom_Mode_0.bin` | A50/WM1: 1,536 bytes `35134b7f7376647a71af1dc30d849afdbc35698d0c1dede1ed1b63a6fb7aee76`; W1: 60,000 bytes `dfc87d4b071c8b6a295690daefc2df889e827c393ae0411d54bcd14d5d3956f4` | W1's file is byte-identical to A50/WM1 `DseeAi.bin`, not a documented safe A40 tuning port; treat as a custom-mod change, not a WM1 candidate. |
| `DseeAi.bin` | A50/WM1: 60,000 bytes, identical `dfc87d4b071c8b6a295690daefc2df889e827c393ae0411d54bcd14d5d3956f4`; W1 tree did not expose this filename | No WM1/A50 data difference; A50 already has it. |
| `DseeAi_HP_ICX1290.bin` vs `DseeAi_HP_ICX1291.bin` | The 60,000-byte coefficient blobs are identical; model names differ | Do not rename/copy merely to impersonate WM1. |
| `DseeAi_HP_ICX1290.dcfg` vs `DseeAi_HP_ICX1291.dcfg` | 20 bytes; A50 `0000000000000000000000000100000002000000`; WM1 `0000000000000000000000000100000001000000` | The last 32-bit field differs `2` vs `1`; semantically not established; not safe to replace A50's file blindly. |
| `DseeHxCustom_HP_ICX1277/1278/1280.dcfg` | 1277 and 1280 identical; 1278 A50/WM1 ends `...0100000000000000`; W1 ends `...0100000002000000` | W1-only difference; do not port without establishing that A40 actually selects ICX1278. |
| ClearPhase `.lps` | A50 has NC31/NW500N/NW750N data at 44.1/48/88.2/96/176.4/192 kHz. WM1/W1 inventories expose no matching `ClearPhase` directory entries | Do not transplant headphone-specific files from a different device; these are not WM1 tuning candidates. |
| `/usr/share/audio_dac/ov*.tbl`, `tc*.tbl` | A50 `ov_1290.tbl` SHA `3000a4edb25f30f54f2e6e930db507fb984faea3d08dd4c39580da73512ea890`; WM1/W1 `ov_1280.tbl` SHA `0902981b0b00b5f98eb04d00713f4ddc96f4bb91af76289d8cce15486c30a9c7`. A50 `ov_dsd_1290.tbl` and WM1/W1 `ov_dsd_1280.tbl` are identical SHA `2f0c7f3a75a3ae3f730d493e1ef0701250f7127aa163436dbb6ceffa2123da7a`; CEW equivalents are also identical. `tc_1290.tbl` SHA `3dfd8d0c30624b2cb9be81699c4fbe717fb2454ea8f7b83839a411ce90971ff7`; `tc_1280.tbl` SHA `18992d7cafec23deec58f28c470304715f7fc2b097f07fb2c904d06e2eb30380`. | Analog codec/register tables are not safely portable; leave A50's model-specific `ov`/`tc` tables unchanged. Do not use filename similarity as a gain or LPF guarantee. |
| `/etc/asound.conf` | SHA-256 `4ed9cd34141a14ac1a29c0527692243dd679ffae90f50d50a47d95dfd3957a03`, identical | No port needed. |

Potentially useful **software-only** reference: WM1/W1 `libEffectCtrlDmp` and sound-service have `DcPhaseLinearizer`, `DcPhaseFilterType`, `Vinylizer`, DSEE HX Custom setters, and `Resampler`/`SRConv` symbols. The A50 base already has these APIs; `libEffectCtrlDmp` `SetDcPhaseFilterType` is `0xfe61`, `SetDcPhaseLinearizer` is `0xfd29`, `SetVinylizer` `0xffc1`, `SetVinylizerType` `0x100f9`. `libSoundServiceFw` exposes `Resampler::Configure` A50 `0x10c019` and `ProcessLib` A50 `0x10c30d`; those are the most relevant extension seams. The existing `DseeHxCustom` and `DseeAi` binaries/tables are distinct; no safe WM1 DSP coefficient difference was proven for the common tables. No evidence supports copying S-Master gain, BTL gain, DAC filter, or model-specific `ov`/`tc` tables to A40.

## 3. `libsoxr` integration design for `libCustomDsp.so`

No `libCustomDsp.so` or `libsoxr` was found in `/vendor/sony/lib` in A50, WM1 or W1 system images; `tools\custom_dsp` contained only an empty `tests` directory in this workspace. This is an integration **specification**, not a claim that the library or hook is already shipped. Keep this as a separate, opt-in library and preserve the existing `Resampler` as fallback.

### ABI and processing seam

* Build ARMv7-A hard-float (`arm-linux-gnueabihf`, `-mfpu=neon-vfpv4`, `-mfloat-abi=hard`, `-O3`, `-fPIC`, no x86 SIMD); use libsoxr 0.1.3 or a pinned reviewed revision, `SOXR_FLOAT32_I/O` for the public data path and no dynamic allocation in the steady state. Export an opaque `custom_dsp_handle*` with `custom_dsp_create(config)`, `custom_dsp_process(handle, input, n_in, output, capacity, n_out)`, `custom_dsp_flush`, `custom_dsp_reset`, `custom_dsp_destroy`, `custom_dsp_get_delay`, and `custom_dsp_get_stats`. Keep ABI versioning explicit (e.g. `custom_dsp_api_version() == 1`).
* Public `CustomDspConfig`: `input_rate`, `output_rate`, `channels=2`, `phase` enum, `quality`, `output_route` (local/USB/Bluetooth), and block size. `process` accepts interleaved stereo float32, reports consumed/produced samples and clip count; never silently switch channels or endian order. Use an explicit fixed-ratio setup, not `SOXR_VR`/clock drift mode; the input/output family is fixed per session.
* The seam is the A50 sound-service `pst::services::sound::mobile::Resampler` (A50 `Configure` `0x10c019`, `ProcessLib` `0x10c30d`, `IsSRConvNeeded` `0x10c451`, `Drain` `0x10c4ad`). Proposed call order: existing config/route selection -> `custom_dsp_create` for the chosen fixed ratio -> existing `ProcessLib` data handoff to `custom_dsp_process` -> `Drain` to `custom_dsp_flush` -> destroy/reset on discontinuity. No firmware binary patch is included; retain a feature flag and fall back to the existing conversion if symbol/ABI/version validation fails. Prefer `dlopen("libCustomDsp.so")`/explicit dlsym from an integration shim or a narrowly scoped linker dependency; never `LD_PRELOAD` over the whole process.
* The `soxr_quality_spec(SOXR_HQ, 0)` baseline is preferable to `SOXR_VHQ` on the target; set `q.phase_response` explicitly to `50` (linear), `0` (minimum), or `25` (intermediate), and `q.precision=20` initially. Use `soxr_io_spec(SOXR_FLOAT32_I, SOXR_FLOAT32_O)` and `soxr_create(in_rate, out_rate, 2, &error, &io, &q, &runtime)`. Set `runtime.num_threads=1` to avoid oversubscription; an optional second worker is only for a measured benefit. `soxr_process` is called with `SOXR`'s `soxr_in_t`/`soxr_out_t` and `idone`/`odone`; append drain output after `soxr_process(handle,NULL,0,...)` until `odone==0`. `soxr_delay` and `soxr_num_clips` should be exposed in stats. Use `soxr_clear` for discontinuities and `soxr_delete` on close. Default runtime/phase configuration must be explicitly verified against the pinned `soxr.h` at build time.

### Rate and output policy

| Input family | Local wired / USB output candidates | Bluetooth cap |
|---|---|---|
| 44.1 kHz | 44.1 (bypass), 88.2, 176.4 kHz | max 88.2 kHz only if codec/link actually supports it; otherwise 44.1 kHz |
| 48 kHz | 48 (bypass), 96, 192 kHz | max 96 kHz only if codec/link actually supports it; otherwise 48 kHz |
| 88.2 / 96 / 176.4 / 192 kHz | preserve input when equal/above chosen ceiling; do not upsample from 88.2 to 96 or 96 to 176.4 | cap at 96 kHz: 88.2 may stay 88.2 if supported; 96 stays 96; higher input must use an explicitly selected, separately tested downsampling policy (not silently integer-ratio cross-family conversion) |

Use integer-multiple upsampling only: `44.1 -> 88.2/176.4`; `48 -> 96/192`. Do not cross families (44.1 to 96, 48 to 88.2); for a nonmatching input/endpoint combination, preserve native output or use the existing fallback and log it. A BT auto-cap of **96 kHz** is a policy ceiling, not a claim that SBC/AAC/LDAC or the active link negotiates 96 kHz; choose the actual negotiated rate when lower. For local 192 kHz and BT 96 kHz the audio service must still see coherent rate metadata and no `soxr` resampling in a bypassed native DSD path.

### CPU/RAM and test plan

Dual-core Cortex-A7 1.3 GHz: initial planning estimate for stereo 44.1->176.4 or 48->192, HQ fixed ratio, `phase_response=50`, one worker: **20–35% of one core** (roughly 10–18% aggregate CPU), **8–16 MiB peak extra** for library, filters/history and bounded buffers. Reserve **<25% aggregate CPU** and **<20 MiB** for an initial target; these are estimates, not measurements. For a 256-frame input at 48 kHz and 4x output, stereo float32 input is 2 KiB and output 8 KiB per block; 4 queued blocks plus filter history/state are budgeted under 2 MiB, but reserve 8–16 MiB for libsoxr/allocator and coexistence. A 48->96/44.1->88.2 ratio should be cheaper; minimum phase reduces delay but may increase pre-ringing trade-offs, not guarantee CPU savings. The kernel and codec I/O, BT, UI and existing sound pipeline share cores; benchmark each phase and ratio on hardware before enabling by default.

* Correctness: 1 kHz at -6 dBFS; impulses; silence; DC; Nyquist-band tones; 44.1/48 and all integer ratios; stereo channel identity; flush/drain length; discontinuity reset; 256/512/1024-frame boundaries; bypass vs resample byte/level checks.
* Safety: assert finite samples, no clipping/NaN, peak/headroom and latency; enable `soxr_num_clips` diagnostics. Compare linear, intermediate and minimum phase impulse/group delay and stopband attenuation; document measured values rather than assuming a specific latency.
* Performance: measure aggregate CPU, process RSS, P95/P99 per-block time, underruns, BT cap, and 15-minute playback for all three phase modes at 176.4/192 kHz. Keep default disabled if >25% aggregate CPU or >20 MiB extra RSS, or if output underruns occur.
* No A/B blind listening claim is made. DSEE, Vinyl and DC Phase may coexist only if explicitly tested for ordering/latency; keep native DSD bypassed and test that enabling a custom PCM resampler does not accidentally reroute DSD.
