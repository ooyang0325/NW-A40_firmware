# Milestone 1 v2.21: Bluetooth EQ, LDAC HQ UI, and live Bluetooth Information

## Scope and status

This is static ARM/Thumb and Qt resource analysis. No ADB, device flash, commit, or modification outside `tools\firmware_analysis\m1_v221_ui_bt` was performed. All VAs below are ELF VAs, not Ghidra's `0x10000`-offset addresses. For the `.text` and `.rodata` regions cited below, file offset equals VA; the UI `.data.rel.ro` has VA minus file offset `0x1000`. The v2.20 image was read directly with `dissect.extfs`.

| v2.20 path | SHA-256 |
|---|---|
| `/vendor/sony/bin/HgrmMediaPlayerApp` | `6d59db5b2ea80a20289b15bd0e731373584df072d6d1bc1332518b5d9bb1de19` |
| `/vendor/sony/lib/libSoundServiceFw.so` | `50b275d74958c5a0b2a37cfe079b2e0a7803a65a6b17e07a81de195522d85d19` |
| `/vendor/sony/lib/libEffectCtrlDmp.so` | `d0c797c96479fb2272ffe009edbee037a747a8302557ca5a079297a4b599f45e` |
| `/vendor/sony/lib/libBtTransmitterService.so` | `bdb2bcc07698e9e6d99608a0fca2ef42ccc009cea2134ee345d1566798a0ac0e` |
| `/vendor/sony/lib/libBtMw.so` | `4ae38c0ea6ba1a66914f4458aa03b93249e7a3c175a20bf8f6e80645868ca05d` |
| `/vendor/sony/lib/libOneTrackPlayerService.so` | `7b7297293e3b236c92dacc585da04dad62ee5ad096c338f1d711f0bc410d8cf8` |

The extracted A50 UI is a different baseline (`060113187ae47c839af6b2388d286bae46f411ffe8721f15a48424cf204725dc`). The extracted A50 effect library is also different (`83b1b1e87d434a0af640f1407dedf207bf10de4bea1a3c1243d61937f637f402`); v2.20's effect library is byte-identical to the Walkman One A40 26.09 copy, not the A50 extracted library. The patcher accepts both effect baselines and selects their different getter addresses. The UI resource being patched is identical in the A50 and v2.20 binaries; the whole-file hashes differ elsewhere.

## 1. EQ / Tone / sound effects over Bluetooth

### Output routing and gates

`libSoundServiceFw.so`:

| VA | Observation |
|---:|---|
| `0xfc568` | `RendererDmpMaster::GetMapDevToAudioHal`: output `1`, `2`, `3` share the renderer's local HAL string; output `5` is `a2dpsnksingletrack` (`0x190d1b`); output `4` is `uacalsasingletrack` (`0x190d2f`). |
| `0xfc52c` | `RendererDmpMaster::IsA2dpSnkMode`: field `+0x118 == 2`. |
| `0x106990` | `FilterInConfig::OutputToProcess`: `cmp r2,#4`, `cmpne r2,#6`, then `cmp r2,#5`; outputs `4` and `6` are rejected, `5` is conditional on `+0x1d`. `1`, `2`, `3`, and `7` are not rejected by this function. |
| `0x1069dc` | `FilterInConfig::AllowToProcess`: field `+8` rejects immediately; same `4`/`6`/`5` checks, then `+0x1e` and `+0x1c` can reject. `+0x1c` is Source Direct. |
| `0x1065c6` / `0x1065e8` | `FilterInConfig::Load`: DMP keys `0x3c` and `0x3d` are read and normalized to `+0x1c` and `+0x1d`; key `0x3d` is Bluetooth sound effect (`btaudiosoundeffect`, `0x191aa9`). |
| `0x1015d8` | `FilterChain::ConfigureDoProcess`: `0x1016e8` calls `OutputToProcess`; `0x10173a` writes chain `+0xc0`; `0x10174c/0x101762` write effect-map `+0x24`. |
| `0x11c330` | `Eq10band::UpdateProcCond`: map key `+0xfc`; map value `+0x14`; effect enable `+0x129`; `UsingEq` is `+0x154`. v2.11 patch `0x11c34c 4d68 -> 37e0` bypasses map and `0x11c3cc 022808bf -> 032818bf` changes `UsingEq` from `2` to `3`. |

The v2.20 sound patch only overrides `OutputToProcess`/`AllowToProcess` for **output 5, A2DP Sink**, at `0x1069b2` and `0x106a06` (`487f -> 0120`). The A2DP Source output assignment is not explicitly named in this renderer map; outputs `1/2/3` share the normal local HAL and are allowed by these gates. Output `7` is also allowed but not assigned a HAL here. The sound service therefore provides no evidence for an output-5 gate blocking A2DP Source. The v2.20 patch does not fix source-side policy, UI availability, or a player bypass.

`libEffectCtrlDmp.so` exposes `SetBtAudioSoundEffect` (`0x103f0` A50 / `0x10544` W1), `IsBtAudioSoundEffectOn` (`0x104e8` A50 / `0x1063c` W1), and `UpdateBtAudioSoundEffectOnOff` (`0x14818` A50 / `0x14894` W1). The setter stores the supplied bool at object `+0xa6`; the getter loads that field. The updater writes zero when DMP lookup fails (A50 `0x14896`; W1 `0x14912`). The UI imports both setter and getter; raw UI strings include `SoundServiceWrapper::Err dmpapp::SoundEffect::SetBtAudioSoundEffect(bool)` at `0x3dbdeb`, getter at `0x3dbe35`, and logs at `0x3dcc3a/0x3dcc5a/0x3dcc76`. The default DMP key is not proven from the shipped image; a missing key is a verified zero-default path, not proof that the user's key was absent.

The optional `--bt-effect-on` patch replaces the getter's field load with `movs r0,#1; nop` (A50 `0x10508`, W1/v2.20 `0x1065c`, `94f8a600 -> 012000bf`). It preserves initialization, stack guard and return; it does **not** modify the setting value or sound filter. It makes the UI-facing getter report ON even when the stored policy is OFF, so it is deliberately opt-in and can mask an explicit OFF. The output-5 sound-service override is already present in v2.20 and is not reapplied.

### Device log: `DmcOmxSoundEffectCmp.c:1033`

`libOneTrackPlayerService.so` strings: source path at file `0x1dc520`; `processBufferConvert` at `0x1dc63e`; `configStereoSoundEffect` at `0x1dce75`; `updatePcmMode` at `0x1dcc6e`. The exact line `1033 = 0x409` is `0x57b58 40f20941 movw r1,#0x409`, followed by `0x57b5c c1f766fc bl #0x1942c`. The literal at `0x57b3e` resolves to `0x1dccf4`: `outSamplingRate:  [%ld]->[%ld]`. It compares `sp+0x14` with `[sb,#0x150]` at `0x57b24–0x57b28`; if different it logs and sets `r0=1` at `0x57b60`, then continues to `0x57b62`. This is a sample-rate mismatch/changed-output diagnostic, **not** evidence that EQ is bypassed. The following lines are `0x40d` input sample rate, `0x40e` channel count, and `0x40f` bits per sample. No OneTrack binary patch is proposed: the reported log has no message payload, and this branch is not an EQ bypass.

## 2. Explicit LDAC HQ / Wireless Playback Quality

The screen is `qrc:/sid_3112_set_wireless_quality/BtWirelessQualitySetting.qml` at UI file `0x3f80d9`; parent `AudioConnectSetting.qml` is `0x3f812d`. Qt RCC registration at UI `0x10c850` passes tree `0x68937d`, names `0x689647`, data `0x68a2dd`. The quality QML is uncompressed at `0x68b8c5` (RCC node 15: flags `0`, data offset `0x15df`). It renders `setting_list` and `modelData["title"]`, `["description"]`, `["checked"]`, `["value"]`; selection emits `selectWirelessQualitySetting(modelData["value"])`.

The C++ option initializer around UI `0xfe358–0xfe47e` establishes:

| UI key | generic value | text |
|---|---:|---|
| `230013` at `0x404505` | `2` | LDAC - Sound Quality Preferred |
| `230014` at `0x40450c` | `3` | LDAC - Connection Preferred (Auto) |
| `230071` at `0x404513` | `4` | aptX HD |
| `230072` at `0x40451a` | `5` | aptX |
| `230011` at `0x404521` | `0` | SBC - Sound Quality Preferred |
| `230012` at `0x404528` | `1` | SBC - Connection Preferred |
| `200043` at `0x40452f` | n/a | description field for the final SBC option |

The options are initialized from `r5` plus stride `0x10`; the option value is field `+8`. `0xfe38c movs r0,#2; 0xfe38e str r0,[r5,#8]` is the LDAC sound-quality option. `0xfe3ba movs r0,#3; 0xfe3bc str r0,[r5,#0x18]` is LDAC connection; `0xfe3e8 movs r0,#4; 0xfe3ea str r0,[r5,#0x28]` is aptX HD; `0xfe416 movs r0,#5; 0xfe418 str r0,[r5,#0x38]` is aptX. The final two SBC values are `0` and `1`.

`BtTransmitter::SetBtSoundQualityBT` at UI VA `0x1eab24` logs `BT SetBtSoundQualityBT[%d]` (string `0x3de942`). Its `tbb` at `0x1eab6a` uses offsets `03 06 0d 12 16 1c`. Generic values `2` and `3` enable LDAC; `2` passes service LDAC quality `1`, `3` passes service LDAC quality `3`. The latter is exactly the live log value `3`. `libBtTransmitterService.so` `SetLdacSoundQuality` at `0x630c` compares service quality `<=2`; the original table at `0x1c0f0` is `[1,0,2]`. Generic `2` (sound-quality preferred) therefore maps to internal `0`. Generic `3` (connection preferred/Auto) passes service `3`, stock maps it to `0xff`, and middleware `BtMwAvSrcRequestSetLdacQuality` stores that value unchanged (`0xb5e8`); the external codec/ABR treatment of `0xff` is not proven. v2.20 changed service `1/2` to `1` and middleware default `0` to `1`; this is why v2.20 cannot cleanly distinguish the user-selectable modes.

`--ldac-toggle` restores stock table entries `0x1c0f4 01000000 -> 00000000` (service 1 -> internal 0) and `0x1c0f8 01000000 -> 02000000` (service 2 -> internal 2), and middleware default `0x17014 0463 -> 0163` (internal 0). It does not force all modes to one value. It leaves generic `3`/service `3`/internal `0xff` unchanged to preserve stock Auto behavior; it does not claim external adaptive fallback is fixed. The user-facing label `230013` is patched in all 13 QM locales, for both `QObject` and `dmpapp::AudioConnectSettingViewModel`, to `LDAC HQ (990kbps)` where it fits, `LDAC HQ 990` for Chinese (11 UTF-16 units), and `LDAC HQ` for Japanese (8 units). Translation field lengths and QM hashes remain unchanged; padding is UTF-16 spaces. The existing Auto label remains intact. `--ldac-toggle` is therefore a real explicit HQ option with the existing Auto option, not a claim that 990 kbps is negotiated in every environment.

## 3. Live Bluetooth Information

`BtInfomation.qml` is the Bluetooth Information screen (title `230004`); `BtDeviceInfo.qml` is a separate Device Information screen (title `230037`). The former is embedded compressed at `0x690ce7`: stored compressed length `0x6fb = 1787` (includes the four-byte uncompressed length), uncompressed `0x1cff = 7423`, zlib starts `0x690cef`, ends `0x6913e6`. RCC node 50 at `0x689639`: name offset `0xbc4`, flags `1` (compressed), data offset `0x6a08`. The C++ `BtInfomationViewModel` Qt meta string is at file `0x882ff4`; `infomation` is its QML property. Translation keys `230031/230032/230033` are Bluetooth Version / Device Name / Profile/Version. The current page binds `model:infomation` and `item.info = infomation[index]`; it does not bind connected peer, codec, or sample rate.

Existing APIs: `BtTransmitterServiceClientFactory::CreateInstance` at `0xe840` (factory returns the client object); `ServiceClientBase::Connect` imported as `_ZN3pst8services6binder17ServiceClientBase7ConnectEv`; `GetSoundStatus` vtable slot `0x68` observed in UI `0x1ed21c`; `GetConnectInformation` vtable slot `0x14` follows the interface order and takes `(vector<uint8_t>&, string&)`; `GetAvSrcConnectionStatus` is slot `0x0c`. The service client `GetConnectInformation` starts `0xf7b0`, and `GetSoundStatus` starts `0x122c8`; both call `ServiceClientBase::GetService` with `this+4` (`0xf7f8/0x12312`). The helper therefore calls `Connect(this+4)` explicitly. `GetSoundStatus` returns codec/frequency/channel/SCMS references; it is a `void` call with four output pointers. UI `BtTransmitterImpl::GetConnectCodecStatus` at `0x1ed1e8` maps raw codec `1 -> LDAC`, `2 -> aptX`, `4 -> aptX HD`, `8 -> SBC`; other values are reported as Unknown by the helper. Frequency is currently shown as `Sample rate code` rather than inventing a Hz conversion. The helper also shows connected status and peer address/name when available; bitrate is not exposed by the transmitter API inspected here (`GetBitrate` belongs to the separate sink/player service).

`--bt-info` patches only this compressed RCC resource in-place. It creates the optional plugin dynamically with `Qt.createQmlObject('import V221Bt 1.0; V221Bt {}',base)`, adds a `rows` property `(infomation||[]).concat(v ? v.rows : [])`, and binds both model and item to `rows`. This preserves the stock page when the plugin is absent. It removes nonfunctional comments after the header to keep zlib below the fixed 1783-byte slot; copyright is preserved. The patch updates compressed/uncompressed length fields and zero-pads unused bytes. No following RCC resource is moved.

`v221_bt_plugin.cpp`, `qmldir`, and `build_v221_bt_plugin.sh` provide the working plugin source and build contract. It uses the exported factory, service vtable, timer refresh, and Qt `Q_PROPERTY` notifications. Install `libv221bt.so` and `qmldir` at `/vendor/sony/qml/V221Bt/` (the application's Qt QML import path includes `/vendor/sony/qml`); the plugin is only loaded when the Information QML is opened. Build with the Sony Qt 5 ARM SDK and libc++ ABI: `QTDIR=... CXX=... sh build_v221_bt_plugin.sh`. The host lacks an ARM Qt SDK/compiler, so source compilation and device behavior were not claimed as verified. The plugin is intentionally not a binary-size hack: it adds no executable text and does not change ELF sizes. The plugin's ABI is based on the verified service vtable and client factory; parent integration must compile/install it and verify live peer/codec/sample-rate behavior.

## Reproduce

```powershell
python -B -m unittest discover -s tools\firmware_analysis\m1_v221_ui_bt -p test_patch_v221_bt_ui.py -v
python -B tools\firmware_analysis\m1_v221_ui_bt\patch_v221_bt_ui.py --image optimized_v2_20\system.img --output-dir tools\firmware_analysis\m1_v221_ui_bt\patched --ldac-toggle --bt-info
```

`--bt-effect-on` is optional and deliberately separate. `--image` reads ExtFS without modifying it; `--input-dir` also accepts a flat or extracted root. The patcher verifies whole-file SHA-256 and exact byte preconditions before writing, writes only to the selected output, and emits `manifest.json` with old/new bytes and hashes. The stock extracted TX/MW are accepted unchanged for `--ldac-toggle`; only v2.20's forced bytes are restored. The unit suite covers A50 and W1 effect baselines, v2.20 hashes, all 13 translations, fixed RCC boundaries, helper ABI contract, and input immutability.
