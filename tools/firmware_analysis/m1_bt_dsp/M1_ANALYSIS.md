# Milestone 1 — Bluetooth DSP and codec analysis

## Scope and disposition

Static ARM/Thumb analysis only; no device/ADB commands were run. Inputs are the A50 port rootfs and the v2.11 sound-service patch definitions. The patcher writes selected copies only; it never modifies source files. The v2.11 base `libSoundServiceFw.so` is byte-identical to the A50 extracted library. The separate WM1 3.02 and Walkman One A40 26.09 sound libraries are identical to each other but are not supported patch inputs.

**Implemented:** A2DP receiver processing enablement and DC phase/EqTone map bypasses; transmitter/middleware LDAC quality selection; transmitter/middleware SBC bitpool selection; a fixed AAC encoder bitrate override. **Not implemented as device-proven:** A2DP source UI routing, LDAC adaptive fallback prevention in the external stack, codec renegotiation, and AAC integration into the Bluetooth source path. The patcher fails closed for unknown hashes and bytes; it does not claim that a patch which is safe to apply is safe to run on a device.

## Reproduce

From the repository root:

```powershell
python -B -m unittest discover -s tools\firmware_analysis\m1_bt_dsp -p test_patch_m1_bt_dsp.py -v
python -B tools\firmware_analysis\m1_bt_dsp\patch_m1_bt_dsp.py --output-dir tools\firmware_analysis\m1_bt_dsp\patched --bt-dsp --ldac-hq --sbc-xq --aac-hq
```

`--input-dir` defaults to `extracted\mrw_a50_port\rootfs_system`; it also accepts a directory containing the libraries, or a v2.11 input tree. Select only desired flags; with none, all are selected. Each output file is copied to the output directory with its original basename; `manifest.json` contains ordered flags, input/output paths, original and patched SHA-256, lengths, offsets and old/new bytes. Inputs are verified against complete SHA-256 baselines before any patch is applied. Already-patched files are rejected (idempotency is deliberately not accepted); patch a fresh copy for each run. The patcher does not import or invoke the v2.11 installer.

The optional `probe.py` is a read-only ELF/Capstone helper: `python tools\firmware_analysis\m1_bt_dsp\probe.py libSoundServiceFw.so dis 0x106990 0x106a3c` (also `syms`, `strings`, `sections`, `data`, `literals`). Capstone 5.0.7 and pyelftools 0.33 were available; `-B` avoids bytecode files outside the deliverable directory.

## Sound service and v2.11 composition

### Baselines

| Library | Size | SHA-256 |
|---|---:|---|
| `libSoundServiceFw.so` (A50, v2.11 input) | 3,347,828 | `ad2dbc8a3a7eb3c1064b7a7fd52221e1b5f23104796b934278cd4bb8a5ef2cf0` |
| `libSoundServiceFw.so` (v2.11 output, reconstructed from its exact patches) | 3,347,828 | `398a2f36f72278e10c768a0ccb5858c15ab6ab240386c1c6461e938ba2d9ff11` |
| WM1 3.02 / Walkman One A40 26.09 sound library (comparison only) | 3,306,868 | `6cfb1d17860f7657fc5e19ddf41b03f98b33b16d230e0d15e591ade15e021d83` |
| `libBtTransmitterService.so` | 120,916 | `2f445f6eae07ca448e74a4018fb25ea5805f35d0a8fe59a4bd5761deb33a8768` |
| `libBtMw.so` | 154,452 | `4d07f1c1080135253be96868a25ae7e6ae7694d73999a0a424d45f8081e1ef2e` |
| `libldacBTBC.so` | 85,780 | `5b52aae5319221591d6f8580158e10eef0e7cb4d74c569d3bba6225ec7cf0c15` |
| `libsbc_enc.so` | 47,228 | `28e5e779f8ee2e06d5a1939e2ef58c63ca10c43de4156ce53789d93379888b32` |
| `libFraunhoferAAC.so` | 584,096 | `b1c5ec9fb761e3b20ea11363334b58188946374a1c643060ac2dcf255db83f6e` |
| `libBtPlayerService.so` | 202,796 | `3219b69d9f368ffe5aaa84a26e7d6c7cd377f1fceb45109c9e6a6eee53932d79` |
| `libaudiohal-a2dpsnksingletrack.so` | 200,080 | `d59ee212b286b055085a06c029bbdd428effe69f42344e6c9c4e8a7b65fcf46f` |

The sound ELF `.text` is VA/file `0x5fcc0`, size `0x129e79`; `.rodata` is VA/file `0x1905c8`, size `0x129ca8`; `.data.rel.ro` is VA `0x2bbdc0`, file `0x2badc0`, size `0x18c4`. The sound file's `.bss` is VA `0x331568`, file `0x330564`, size `0x10394`; static map contents there are runtime-created and cannot be read as file bytes. The prior Ghidra reports display an image base of `0x10000` and therefore show an address `0x10000` above ELF virtual addresses; all addresses below are **ELF VAs**, and all listed `.text` patches have **file offset equal to VA**.

Existing v2.11 sound patches, from `build_v2_repair_final.py` (unchanged):

| File offset | Original | v2.11 | Meaning |
|---:|---|---|---|
| `0x070148` | `b4402c00` | `c4402c00` | FilterChain slot 5 eq6band → eq10band |
| `0x07014c` | `96402c00` | `c6402c00` | FilterChain slot 6 vpt → eqtone |
| `0x11c34c` | `4d68` | `37e0` | Eq10band::UpdateProcCond jumps past the map gate |
| `0x11c3cc` | `022808bf` | `032818bf` | Eq10band `UsingEq` compare 2 → 3 (later IT `moveq` becomes true for 3) |
| `0x11cc38` | `80b56f46` | `01207047` | Eq10band::IsAdaptedDevice returns true |

The M1 patcher explicitly accepts that v2.11 hash, verifies all five v2.11 bytes, and does not overlap them. The v2.11 installer also patches the UI/player application; M1 does not modify it.

### Confirmed DSP gates

`FilterInConfig::OutputToProcess` at VA `0x106990`, size `0x4c`, explicitly returns false for field-zero values `4` and `6` (comparisons `0x1069a6/0x1069aa`). It loads field `+0x1d` at `0x1069b2` only for value `5`; if zero, it returns false; otherwise returns true. `FilterInConfig::AllowToProcess` at VA `0x1069dc`, size `0x60`, also returns false if field `+8` is nonzero, for `4/6`, or when field `+0x1e` or `+0x1c` is set. `+0x1c` is Source Direct, as `FilterInConfig::Load` reads DMP key `0x3c` at `0x1065...` and writes it to `+0x1c`; `+0x1d` is populated from DMP key `0x3d`. The precise UI name for key `0x3d` is not assumed; it is separate from Source Direct and is used by the output-5 gate. The patch overrides the gate only for output 5; non-Bluetooth `4/6` and Source Direct logic remain unchanged.

`libEffectCtrlDmp.so` exposes `SetBtAudioSoundEffect` (`0x103f0`), `IsBtAudioSoundEffectOn` (`0x104e8`), and `UpdateBtAudioSoundEffectOnOff` (`0x14818`). The UI `HgrmMediaPlayerApp` imports those exact APIs and contains `SoundServiceWrapper::SetBtAudioSoundEffect` / `IsBtAudioSoundEffectOn` strings at file `0x3dbdeb/0x3dbe35`. The sound service contains `btaudiosoundeffect` at `0x191aa9`. This is strong corroboration that key `0x3d` is the Bluetooth sound-effect policy, although the DMP numeric key mapping is not independently decoded in this report. The patch bypasses that policy for output 5; UI visibility/feature gating is not changed.

`RendererDmpMaster::IsA2dpSnkMode` at VA `0xfc52c`, size `0x3c`, returns true when field `+0x118 == 2`. `GetMapDevToAudioHal` at `0xfc568` maps output `5` to the literal `a2dpsnksingletrack` (`0x190d1b`) and output `4` to `uacalsasingletrack` (`0x190d2f`); outputs `1,2,3` share the renderer's other local HAL string object. `FilterInConfig` field-zero value `5` is therefore corroborated as the A2DP sink path; output `3` is not rejected by `OutputToProcess`/`AllowToProcess`. It is consistent with the normal local/A2DP-source processing route, but the source-side `OutputDevice` enum assignment is not independently proven by these functions. No separate source-side gate was found in these two FilterInConfig methods; do not infer that source-side UI policy or codec routing is unlocked.

`FilterChain::ConfigureDoProcess` at VA `0x1015d8`, size `0x1c4`, controls whether the chain runs. It reads object fields `+0xcc/+0xd0/+0xec`, checks `+0xd4/+0xd8/+0xdc` for route state 3, and at `0x1016e8` calls `OutputToProcess` by `blx` (resolved to `0x5c2a0` thunk). It then sets the chain byte `+0xc0` at `0x10173a` and effect map bytes `+0x24` at `0x10174c/0x101762`. The two FilterInConfig patches therefore affect the chain itself, not only UI presentation.

`EqTone::UpdateProcCond` at `0x123688` and `DcPhaseLinearizer::UpdateProcCond` at `0x118294` each traverse distinct `std::map<OutputDevice,bool>` objects in BSS (global references near `0x33e5a0` and `0x33c548`). The key is field `+0xfc`; map value is node `+0x14`. If the key is missing/false, EqTone loads disabled defaults at `0x123732` and DC phase sets `r6=0` at `0x118334/0x118338`. The M1 branches skip only this map lookup and jump directly to the `ldrb` of effect-enabled field `+0x129`; subsequent processing, configuration and parameter logic are retained. The functions still respect their own enabled state.

`EqTone::IsAdaptedDevice` (`0x124a2c`) and `DcPhaseLinearizer::IsAdaptedDevice` (`0x118694`) independently query the same kinds of maps and return false on a missing key; M1 returns true there as v2.11 already does for Eq10. This broadens adaptation for any device that reaches those functions; FilterInConfig still rejects output `4/6`. The functions are not patched for a bitmask: these are `std::map` lookups, not a single static bitmask.

`DseeAi` and `Vinylizer` do **not** override `IsAdaptedDevice`: dynamic relocation entries at virtual `0x2bd644` and `0x2bd170` respectively name `Filter::IsAdaptedDevice`. That base method at VA `0xfeef8` returns `1` unconditionally (`0xfef16 0120`). The base method is not patched. DSEE and Vinyl are enabled by the chain gate and their own parameters, not by a separate adaptation function in these vtables. `DseeAi::ConfigureEffect` is at `0x141ab8`, `Vinylizer::ConfigureEffect` at `0x126f18`. No UI patch or feature flag is claimed for these.

| M1 sound patch | Original | Replacement | Verified instruction |
|---:|---|---|---|
| `0x1069b2` | `487f` | `0120` | inside `itt eq`: `movs r0,#1` instead of `ldrb r0,[r1,#0x1d]` |
| `0x106a06` | `487f` | `0120` | same conditional replacement in `AllowToProcess` |
| `0x1182aa` | `4d68` | `3ae0` | `b #0x118322` (after DC map, before `ldrb +0x129`) |
| `0x118694` | `80b56f46` | `01207047` | `movs r0,#1; bx lr` |
| `0x1236a0` | `4d68` | `35e0` | `b #0x12370e` (after EqTone map) |
| `0x124a2c` | `80b56f46` | `01207047` | `movs r0,#1; bx lr` |

## Bluetooth codecs

### LDAC

`libBtTransmitterService.so`: `BtTransmitterService::SetLdacSoundQuality` starts at VA/file `0x630c` (identified from vtable and log-string references at `0x6320/0x633a`). At `0x6354` it reads the service quality, compares `<=2` at `0x6356`, indexes a three-word table at `0x635e`, and calls the middleware vtable at `0x6370`. The literal at `0x63a8` resolves to the actual table at `0x1c0f0`: service values `0,1,2` map to internal values `1,0,2`. The library's `BtMwAvSrcRequestSetLdacQuality` at VA/file `0xb5c8` stores the supplied value in object field `+0x30` (`0xb5ea`). `btmwAvSrcInit` at `0x16f84` initializes that field to zero at `0x17012/0x17014`. `btmwAvSrcEncoderInit` at `0x164c8` reads that field at `0x16636` and passes it as `r3` to the encoder vtable call at `0x16650`; it also passes frame/MTU data and a frame-count/quality-dependent `r8` (`3` for <=48000, `4` above 48000 at `0x16602–0x1660a`). This confirms where service quality enters the codec; it does not prove which quality the remote peer or ABR will negotiate.

M1 maps service values `0,1,2` to internal `1` and changes the middleware default from `0` to `1`; it preserves the service `>2` invalid-value behavior (`0xff` at `0x6364`). The middleware patch stores callee-saved `r4=1` (set at `0x16ffc`, also stored to field `+4` at `0x1700c`) instead of `r1=0`; it leaves `r1=0` intact for the following stack-local initialization at `0x17018`. The `1` selection is the original service-mode-0 value and is treated as the high-quality selection; the original service mode 2 is not used. `libldacBTBC.so` `ldac_set_qmode` at `0x4624` and `ldac_alter_qmode_priority` at `0x4868` are present. The former maps quality to internal table entries; the latter checks `r1` against `0/1/2` at `0x4878` and `<=0xc` at `0x48d4`. The LDAC encoder is not patched: internal ABR/fallback behavior and negotiated bitrate are not proven by this static analysis. The 990/660/330 kbps targets are not guaranteed, and selecting 660 versus 990 independently is not implemented. The transmitter table is a safe file edit but is not evidence that the peer can sustain 990 kbps.

| M1 LDAC patch | Original | Replacement |
|---:|---|---|
| transmitter `0x1c0f4` | `00000000` | `01000000` |
| transmitter `0x1c0f8` | `02000000` | `01000000` |
| middleware `0x17014` | `0163` (`str r1,[r0,#0x30]`) | `0463` (`str r4,[r0,#0x30]`, `r4=1`) |

### SBC / XQ

`BtTransmitterService::SetSbcSoundQuality` starts at `0x63b4`. The `cmp r1,#1` at `0x640a`, conditional `mov r6,#0x23` at `0x6412`, and conditional `mov r6,#0x35` at `0x641a` map service mode `1→35` and `0→53`; other modes use zero. `BtMwAvSrcRequestSetSbcBitpool` at `0xb500` stores the requested bitpool at object `+0x2f` (`0xb520`). `btmwAvSrcInit` initializes that byte to `0x35` at `0x17006/0x1700e`. `btmwAvSrcEncoderInit` takes the requested bitpool at `0x164f6` and compares against the negotiated minimum at `0x164fa–0x1650a`; it can choose a higher negotiated value. The selected bitpool is passed to the SBC encoder vtable `blx r8` at `0x165f4`.

M1 selects `43` (`0x2b`) for both service modes and for the middleware default. `libsbc_enc.so` `sbc_get_frame_length` at `0x1714` confirms the frame formula: for Dual Channel (channel-mode `0`), the encoder at `0x17a2` adds `(blocks × channels × bitpool + 7) >> 3`; `0x17b4–0x17c0` shows the multiplication and rounding, and `0x1794–0x179c` adds the SBC header and subband/channel bits. With 16 blocks, 8 subbands, 2 channels, and 43 bitpool, that is `4 + 4 + 172 = 180` bytes, or `495,562.5` bps at 44.1 kHz and `540,000` bps at 48 kHz (frame length × 8 × sample rate / 128). This is the requested `452–551` kbps range at those sample rates, under the explicitly stated Dual Channel assumptions. Joint Stereo/mono/other block counts and negotiated values may differ. The source's `sbc_set` at `0x9484` and `sbc_encode_mtk` at `0x95b8` are verified; `sbc_set` stores channel-mode flags at `0x9514–0x951e` and bitpool at `0x955a–0x955e`. M1 does **not** patch the channel mode; an endpoint which negotiates another mode is not guaranteed to produce XQ rates. The bitpool 43 is a tuning choice, not an encoded product guarantee.

| M1 SBC patch | Original | Replacement |
|---:|---|---|
| transmitter `0x6412` | `2326` (`mov r6,#0x23`) | `2b26` (`mov r6,#0x2b`) |
| transmitter `0x641a` | `3526` (`mov r6,#0x35`) | `2b26` (`mov r6,#0x2b`) |
| middleware `0x17006` | `3521` (`movs r1,#0x35`) | `2b21` (`movs r1,#0x2b`) |

### Fraunhofer AAC

`libFraunhoferAAC.so`: `aacEncoder_SetParam` at `0x26418` (size `0x3ba`); the parameter switch at `0x264c0–0x264ca` subtracts `0x100`, and the case-1 branch at `0x264d0` reaches `0x2663a`. This stores the caller's bitrate in configuration field `+0x10` (`0x26642`). The next case, parameter `0x102`, stores bitrate mode in `+0x14` at `0x26658`, after checking `r5 | 8 == 8`; it is not changed by M1. `FDKaacEnc_AacInitDefaultConfig` at `0x24220` and `aacEncDefaultConfig` at `0x24c86` initialize/copy configuration; `FDKaacEnc_LimitBitrate` at `0x24060` is a separate algorithmic clamp; `FDKaacEnc_GetVBRBitrate` at `0x241dc` and `FDKaacEnc_AdaptThresholdsVBR` at `0x29570` are separate VBR functions.

M1 replaces the 10-byte bitrate setter case with `movw r0,#0xe800; movt r0,#3; str r0,[r4,#0x10]`: fixed **256000 bps** (`0x3e800`). The following unconditional branch is unchanged and still marks configuration dirty (`0x266b2`). This overrides every explicit bitrate request that reaches this library; it does not change VBR mode or AAC quality heuristics, and no import/call from `libBtMw.so` or `libbtstd.so` was found in their dynamic symbol tables. The file is therefore an optional generic AAC patch; it is not claimed to affect the Bluetooth stack unless that stack actually loads this library for AAC encoding. The patch is safe in-place (same size, verified Thumb instructions), but the integration risk is high. No other AAC library/codec wrapper was patched.

| M1 AAC patch | Original | Replacement |
|---:|---|---|
| `0x2663a` | `2069a84200f0a5802561` | `4ef60000c0f203002061` |

### Sink / remaining scope

`libBtPlayerService.so` exposes `BtPlayerService::SetAAC` (`0x185fc`), `SetLDAC` (`0x18698`), `SetLDACBufferControl` (`0x18734`), `GetBitrate` (`0x189c0`), `AudioControl::TransferCodec` (`0x1cc7c`), and `AudioControl::CreateAudioTrack` (`0x1ccd4`). `libBtMw.so` exposes `BtMwAvSnkRequestSettingAac` (`0xa984`), `BtMwAvSnkRequestSettingLdac` (`0xa9e8`), `BtMwAvSnkRequestSettingLdacBC` (`0xaa4c`), and `BtMwAvSnkRequestGetBitrate` (`0xaeac`). These confirm separate sink configuration and bitrate reporting; no sink codec modification is proposed. `libaudiohal-a2dpsnksingletrack.so` is a separate HAL; sound service renderer mapping to it is confirmed, but it is not patched. `libSoundServiceSettingsDmp.so` and `libEffectCtrlDmp.so` were inventoried; no binary patch in them is proposed because the service-side gates above are directly verified. UI feature/availability gating in `HgrmMediaPlayerApp` is not proven; v2.11 UI patches are separate and not changed.

## Risks and verification

- The sound gate override changes A2DP sink behavior regardless of DMP key `0x3d`; a parent/device integration pass must validate that setting and possible audio underruns.
- The DC/EqTone map bypass applies to every output that reaches their `UpdateProcCond`; the top-level filter gate still excludes output 4/6. Runtime CPU cost and output quality are not measured here.
- LDAC selection is a policy change, not an ABR algorithm change. The peer may still request lower quality, and the external stack may fall back; 330 kbps prevention is not claimed as verified.
- SBC 43 can be raised by negotiated minimums. The patch does not force Dual Channel mode; test negotiated channel mode and sample rate.
- AAC is fixed at 256000 bps for any explicit setter call. It is not known to be the A2DP AAC implementation; do not apply this flag to a device without checking that integration. VBR quality selection is not modified.
- Tests: 8 `unittest` cases, including all byte preconditions, ELF structure/size, v2.11 composition, rejection of already patched bytes, corruption failures, Capstone-verified branches/AAC encoding, selection and manifest hashes. No target process or physical device was executed.

Combined hashes (v2.11 sound input plus M1 sound; LDAC+SBC together for transmitter/middleware; AAC alone):

| Library | Combined SHA-256 |
|---|---|
| `libSoundServiceFw.so` | `50b275d74958c5a0b2a37cfe079b2e0a7803a65a6b17e07a81de195522d85d19` |
| `libBtTransmitterService.so` | `566fe3f2d4275a3b6a8f21a4e5511de147977ff3987b0116289bee0cec7a160b` |
| `libBtMw.so` | `a467db79d611a89380cf93504a041415d6d018176961b34076fa3bcd36dfc7a8` |
| `libFraunhoferAAC.so` | `82b746fec778815cb1211ab1e0fb8e44335bfa4a6f911e15a822f0f2709b670b` |
