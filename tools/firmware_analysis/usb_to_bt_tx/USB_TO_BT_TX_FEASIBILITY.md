# Sony NW-A40: USB audio to Bluetooth transmitter with DSP

## Verdict

**GO for a bounded prototype; NO-GO for a stock-mode, zero-patch, guaranteed low-latency or 192 kHz transmitter claim.** Recommend **Path B, in-process native bridge**, with a small explicit USB-transmit mode and an independent output route; do not replace Sony's Bluetooth stack or implement LDAC/aptX. The first milestone should be USB PCM at 44.1/48 kHz, DSP, and SBC, then LDAC/aptX negotiation. The source-side sound-processing gate is not the same as the known A2DP **sink** gate. No hardware conflict was found between USB gadget capture and Bluetooth; software output selection and function-mode policy are separate concerns. The extracted binaries do not establish that USB DAC and Bluetooth A2DP Source coexist in stock operation. No device, adb command, or firmware modification was used.

This is a static A50-port analysis, not a claim that the NW-A40 has run the proposed feature. VAs below are ELF virtual addresses, not Ghidra's prior `0x10000`-offset display addresses. For the relevant `.text` sections, VA equals file offset; for `.data.rel.ro` the two differ. Symbols are demangled in prose; raw names and VAs are reproducible with the companion script. `R` = directly observed in code/config, `I` = engineering inference, `U` = unknown or unverified.

## 1. USB capture path

| Evidence | Observation |
|---|---|
| `boot_unpacked\ramdisk\init.usbcfg.rc` | `sys.sony.config=uac` stops/restarts adbd, sets `sys.usb.config=audio_func,adb`, VID `054C`, PID `0B8C`, writes `android0/functions`, then enables the gadget. The default `adb` mode uses PID `0B8B`; `msc` uses `mass_storage,adb`/`0B8D`. The UAC function is a USB gadget, not USB host. |
| `init.hagoromo.rc` | `hagoromo8` groups `UsbHostConnectionService UsbDeviceConnectionService UsbDeviceAudioPlayerService`; `hagoromo11` runs `SoundServiceFw` at `nice=-15`; `hagoromo27` groups `BtCommonService BtTransmitterService BtBleCommonService BtBleRemoteService BtPlayerService`. USB and BT run in separate service daemons. The USB DAC service has `nice=-10`. |
| `libUsbDeviceAudioPlayerService.so`: `UsbAudioPlayerInhal::Open`, `0x1c4e0` (entry aligned `0x1c4e1` in dynsym), `SetupAlsa 0x1c7b5`, `StartRead 0x1c8a5`, `Read 0x1ca1d` | `Open` calls `snd_pcm_open` at `0x1c57e` (PLT `0x11ca0`); `Open`/`SetupAlsa` use the string `hw:4,0` at file `0x32b2d`. `SetupAlsa` calls `set_hw_params`, then `snd_pcm_prepare`; `StartRead` calls `snd_pcm_start`. `Read` calls `snd_pcm_readi` and handles `snd_pcm_avail`, retries, and overrun. |
| `UsbAudioPlayerCore::OpenInhal 0x17a11`, `ReadThread 0x176a9`, `ReadInhal 0x182b1` | `OpenInhal` loads 16 bytes from `0x17eb0`: `500,10,100,100` (32-bit LE) via `vld1` at `0x17a30`; passes them as `OpenParams` to `Inhal::Open`, then `StartRead`. `set_hw_params` uses fields 0 and 4 as milliseconds (×1000); so **500 ms buffer and 10 ms period are requested** for ordinary PCM, not a 10 ms total pipeline. The other two fields are not assigned a meaning here. The USB ring/monitor has additional buffering and a separate `0x33874` prefill constant `500` in the prior USB latency patch. Do not confuse the 500 ms prefill with ALSA buffer length. |
| `UsbAudioPlayerInhal::set_hw_params 0x1d78d`, `snd_pcm_hw_params_set_*` | ALSA access `3` (noninterleaved), stereo `2`, `set_rate_near`, then buffer/period `*_time_near`. PCM chooses ALSA format enum `10` (S32_LE in the repository's shim); DSD-native chooses `0x30` and multiplies timing by 4; DSD 2.8224/5.6448/11.2896 MHz is converted to 88.2/176.4/352.8 kHz in the code's DSD handling. PCM rate branches include 32/44.1/48/88.2/96/176.4/192 kHz and 352.8/384 kHz in the high-rate branches (not all are necessarily advertised by the gadget/host). The `set_hw_params` implementation explicitly checks 192000 (`0x2ee00`), 352800 (`0x56220`), 384000 (`0x5dc00`), and the 2.8224/5.6448/11.2896 MHz DSD inputs. Actual negotiated format/rate and ALSA period/buffer must be read on-device. |
| `UsbAudioPlayerExhal::Open 0x1accd`, `CreateAudioTrack 0x1af59`, `CreateAudioTrackPCM 0x1bf71`, `CreateAudioTrackDSD 0x1c159`, `WriteTrack 0x1b82d`, `Write 0x1b2e5`; `RingBuffer::Read 0x21ce1`, `Write 0x21d19` | USB `ReadThread` puts data into a ring, starts the writer when prefilled, and `WriteTrack` invokes the sound track vtable `+0x14` at `0x1b8b4`. The service imports `SoundService::CreateTrack` (both PCM and DSD) and `pst::services::funcarch::RingBuffer::{Read,Write}`. It does not import Bluetooth transmitter or `libCustomDsp`. The existing custom DSP ALSA hook cannot intercept `snd_pcm_readi` (it exports `snd_pcm_writei`, not `readi`). |
| `libaudiohal-uacalsasingletrack.so`: `AudioHalInUacAlsaSingleTrack::Open 0x10025`, `Close 0x100a1`, `Write 0x1066d`; `AudioHalOutUacAlsa::Open 0x14f65`, `Write 0x15725`, `SetHwParamsAplay 0x167d1`, `SetHwParamsLegacy 0x170f9` | The UAC HAL is a **playback/output** HAL reached through `SoundServiceFw`/renderer (output `4`). The capture endpoint is separately `hw:4,0` in `libUsbDeviceAudioPlayerService.so`. `Write` dispatches Aplay/Legacy/DSF playback; it is not a source-side Bluetooth encoder. The HAL sets ALSA access `3`, format, stereo (object channel field), and `set_rate_near`; Aplay takes maximum buffer time capped at `500000 us`, then selects a period of about one-quarter when it can. Do not call this the transmitter HAL. |

The USB service's `MakeTrackParam 0x1c281` builds 16/32-bit output from stream bit depth and stereo; `0x1c306` sets `+0x28` to `1` and `0x1c30e` initializes output parameter fields. It should not be assumed that all USB PCM is passed unchanged to Sony DSP: output `4` currently rejects processing.

## 2. USB DAC / Bluetooth mutual exclusion

| Site | What it proves |
|---|---|
| `libSoundServiceFw.so`: `RendererDmpMaster::IsUsbDacMode 0xfc4f5`, `IsA2dpSnkMode 0xfc52d`, `GetMapDevToAudioHal 0xfc569` | `IsUsbDacMode` tests object `+0x118 == 1`; `IsA2dpSnkMode` tests `+0x118 == 2`. The map explicitly maps output `4 -> uacalsasingletrack` (`0x190d2e`) and `5 -> a2dpsnksingletrack` (`0x190d1b`). These are output-device states in one renderer, not separate simultaneous output instances. |
| `libSoundServiceFw.so`: `FilterInConfig::OutputToProcess 0x106990/0x106991`, `AllowToProcess 0x1069dc/0x1069dd`, `FilterChain::ConfigureDoProcess 0x1015d8` | Output `4` and `6` return false in both functions; `0x1069a6/0x1069aa` compare `4/6`, `0x1069fa/0x1069fe` do so again. Output `5` additionally depends on `+0x1d` (DMP key `0x3d`) and `AllowToProcess` checks `+8`, `+0x1e`, and Source Direct `+0x1c` (DMP key `0x3c`). `+0x1d` is Bluetooth sound-effect policy, corroborated by UI `SetBtAudioSoundEffect`/`IsBtAudioSoundEffectOn` imports and `libEffectCtrlDmp`. The stock source-side output is not proven to be `3`, and output `5` here is A2DP **sink** (receiver), not A2DP source. |
| `libFuncMgrServiceFw.so`: `EnterFuncMode 0x7fb5`, `SetBootFuncMode 0x81e1`, `GetCurrentFuncMode 0x822d` | `EnterFuncMode` compares current `+0x30` to requested mode at `0x7fda/0x7fdc`; if different it calls the previous-mode listener at `0x7fec` and updates `+0x30` at `0x80dc`. It then indexes mode tables and calls `SetPath`/USB function APIs. String table has separate `MediaPlay`, `UsbDac`, `A2dpSink`, `Fm`, `DirectRec` at `0xba6c–0xba8f`. This is a single active function mode; `A2dpSink` here is not proof of an A2DP source conflict. |
| `libPathMgrServiceFw.so`: `GetSuitableMediaPlayDevice 0xb5a5`, `ResolveOutputDevice 0xadd1`, `SetOutputDevice 0xae41` | `GetSuitableMediaPlayDevice` prioritizes connected fields `+0x8c -> 5`, `+0x88 -> 4`, `+0x84 -> 3`, and otherwise `+0x7c`/fallback `2`. `ResolveOutputDevice` maps special paths `0/1/2` to output `2` and otherwise applies the same priorities. The map names `UacDevice` and `A2dpSink` at `0x107c0/0x107ca`. This confirms selection among distinct output devices, not a Bluetooth RF disconnect. |
| `HgrmMediaPlayerApp`: `OutputDeviceImpl::UpdateOutputDeviceId` at `0x22cd94` (exact log reference `0x22cdae`); `new OutputDeviceId : %d` at `0x3ecb30` | Code loads a map and writes a single output ID to `this+0x18` at `0x22ce32`. `0x22cdf8` supplies fallback `1` for a missing map key. Embedded QML at `0x5fd5fa` documents `0 Unknown, 1 Headphone, 2 Line Out, 3 Uac Device, 4 BT Audio`. At `0x5fdb14` the `case 3`/`case 4` branches explicitly set USB vs BT audio info `visible=true/false` in opposition. This is a presentation/output selection exclusion, not proof of an RF disconnect. |
| `HgrmMediaPlayerApp`: BT request disconnect/cancel strings `0x3de8d8/0x3de90b`, exact code references `0x1ea69a/0x1ea894`; `BT DisconnectEnd` `0x3dec85`, reference `0x1e8ab8` | The request method at `0x1ea688` calls `0x1ed0e0`; cancellation method at `0x1ea880` calls `0x1ed128` and `0x1ed0e0`. The functions are part of `BtTransmitter` (source log/file `BtTransmitter.cpp`, `0x3defc3`) and do not themselves test USB mode. The search did not identify a direct USB-conditioned call to either method. `0x1ea7c2`/`0x1ea972` are local wrappers around these methods; a UI caller could still invoke them indirectly, so absence of a direct call is not proof of absence of a higher-level policy. |
| `libBtTransmitterService.so`: `SetCurrentSource 0x5d1c`, `GetSocketName 0x713c`, `BtTransmitterExHal::SetAvSrcConnectionStatus 0x9eb4`, `StopSound 0x9de4` | `SetCurrentSource` is a stub: it logs and returns `0` at `0x5d56`; it does not inspect its Boolean or call USB. `GetSocketName` copies a global string at VA `0x1e038` (BSS); its initialized runtime contents are not recoverable from file bytes. `SetAvSrcConnectionStatus` stores `r5` at `this+0x34`, and on state 4 calls `StopSilentWork` at `0x9d40`/sets flags; this is BT streaming status, not USB status. `StopSound` at `0x9de4` clears `+0x2c` at `0x9e0e` and returns. |
| `libUsbDeviceAudioPlayerService.so` and `libBtTransmitterService.so` dynamic imports | USB service imports sound service and `RingBuffer`, no BT transmitter service; transmitter imports `BtAvSrcComponentIf`/`libBtCompIf.so` and libc socket operations, no USB service or USB mode API. `libBtCommonService.so` has `DisconnectAll` but no USB/UAC-specific string or import was found in its dynamic inventory. This is a **bounded negative search**; no assertion that all higher-level state machines are harmless. |

**Hardware:** `mtk_stp_bt_soc.ko` contains `MT662x reset Write/Read` and `mtk_wmt_detect.ko`/`mtk_stp_wmt_soc.ko` are separate modules; `icx_usbconn.ko` is `usbconn`/`usbtrns` and explicitly mentions `gadget_bind_usbconn`/`msc_bind_usbconn`. `init.hagoromo.rc` exposes `/sys/devices/platform/mt_usb/mode` separately from the `mtkbt` daemon setup. The kernel image is present but this study did not disassemble the entire kernel; MUSB versus MT6625L UART/BTIF is not a demonstrated shared audio endpoint. The observed gadget and BT-module resources are distinct and no shared reset/ownership or driver conflict was found in these artifacts. Verify live coexistence and driver state before claiming absence of all kernel conflicts.

## 3. Architecture comparison and exact PCM sink

### Path A — Sony in-stack routing

```
PC -> UAC hw:4,0 -> UsbAudioPlayerInhal -> ring -> UsbAudioPlayerExhal
   -> SoundService track -> RendererDmpMaster -> (new source route) -> BT
```

1. Keep the existing USB player for capture only, avoid two competing capture owners, and preserve its UAC feedback `f_allow/f_valid/f_start/f_thresh/f_plus/f_minus`.
2. Add/enable explicit coexistence in UI/function mode: do not blindly change `A2dpSink` (receiver) mode. The USB DAC function and BT source connection are not inherently the same `FuncMode`.
3. `FilterInConfig` output `4` explicitly rejects DSP. Either add a dedicated new output mode with a BT-capable route and process policy, or narrowly allow `4` in `OutputToProcess` and `AllowToProcess`. The latter alone does not route PCM to BT; it only enables the stock chain. Do not assume bypassing source-direct or output `5` unlocks the source route.
4. Locate and implement the new renderer route to a BT PCM producer. No stock `a2dpsrc` HAL is present in the inspected Sony library inventory; `a2dpsnksingletrack` is a receiver HAL. A patch that merely changes the UAC HAL string to that sink HAL is not a solution.

**Assessment:** most integrated stock DSP/UI, but highest risk and largest unknown: `SoundServiceFw` and the path manager select a single output; no existing source-side HAL/renderer-to-transmitter PCM API was found. It is not the cleanest first milestone. It may be revisited if a source-side renderer ownership path is proven.

### Path B — native bridge (recommended)

```
PC -> UAC hw:4,0 (one owner) -> native bridge PCM queue
   -> libCustomDsp.so dsp_process (or stock FilterChain via a proven route)
   -> BtTransmitterExHal socket / BtAvSrcComponentIf::SendData
   -> BtMwAvSrcRequestSendData -> Sony codec/BT stack -> headphones
```

The key verified entrypoints are:

| Component | ELF VA / behavior |
|---|---|
| `libBtTransmitterService.so`: `BtTransmitterExHal::Init 0x9c84`, `Deinit 0x9cdc`, `StopSound 0x9de4`, `StopSilentWork 0x9d40` | `Init` currently just logs and returns true (`0x9cbc`); `Deinit` calls `StopSilentWork` (`0x9d08`). `StopSound` clears its flag and returns; `StopSilentWork` manipulates the thread/flag at `+0x30/+0x2d`. `StopSilentWork` and `StopSound` are separate symbols despite adjacent code. |
| `BtTransmitterExHal::SetAvSrcConnectionStatus 0x9eb4`, `OnEvent 0x9fc0`, `StartSilentWork 0xa28c`, `WriteSilent 0xa348` | `OnEvent` takes `ipcmw::ipcsocket::EventParam&`; checks event and connection state, obtains PCM parameters, and calls the component vtable `+0x28` (`SetSoundStatus`) at `0xa140`. `WriteSilent` zeroes `0x2000` bytes at `0xa37c/0xa382`, and calls component vtable `+0x2c` at `0xa3aa` (confirmed `SendData` by `libBtCompIf` vtable), with `r1=+0x54` preferred PCM size, `r2=buffer`. `0xa3c6` loops while `+0x2d` is set. This is a strong PCM send insertion point, **but it is silence generation, not an incoming PCM receive loop**. |
| `BtTransmitterService::NotifyOpenAudio 0x83f0`, `NotifyCloseAudio 0x8368`, `NotifyPcmPreferredSize 0x85c0` | `NotifyOpenAudio` at `0x841e` stores zero to a global flag; `NotifyPcmPreferredSize` calls ExHal vtable `+0x10` at `0x85fe` and forwards the callback size. The preferred-size setter at `0xa4f4` clamps requested values above `0x2000` to `0x1000` (`0xa52a/0xa54c`), stores `+0x54`; `0x1000` is the fallback, not a universal frame size. |
| `libBtCompIf.so`: `BtAvSrcComponentIf::SendData 0xda4d`, `StartStreaming 0xda91`, `StopStreaming 0xdad1`, `StopStreaming(time) 0xdb11`, `SetSoundStatus 0xda01` | `SendData` takes `(uint16_t length, uint8_t *data)` and calls `BtMwAvSrcRequestSendData` at `0xda60`; it maps middleware return zero to success. `SetSoundStatus` takes sample rate, channel enum and codec flag. |
| `libBtMw.so`: `BtMwAvSrcRequestSendData 0xb2a5`, `BtMwAvSrcRequestStartStreaming 0xb379`, `BtMwAvSrcRequestStopStreaming 0xb401`, `btmwAvSrcEncoderInit 0x164c9` | `SendData` checks connection `+4==5`, active `+0x2c` and codec; dispatches virtual send at `0xb322` with `r0=bytes, r1=length` (the wrapper passes length then data; verify ABI at the actual call). At `0xb2e6` it selects SBC at vtable `+0x64`; branches select LDAC at `+0x88` and aptX/other at `+0x9c`. `EncoderInit` invokes the codec-specific implementation; `libBtMw`/`libBtCompIf` are the right place to leave encoding/negotiation. |
| `libBtMw.so`: `BtMwAvSrcRequestSetLdacQuality 0xb5c9`, `BtMwAvSrcRequestSetSbcBitpool 0xb501`, `BtMwAvSrcRequestSettingAptxClassic 0xb635`, `BtMwAvSrcRequestSettingAptxHD 0xb695` | Codec policy exists separately; no patch to codec implementation is necessary for the bridge. `libaptX-1.0.18-rel-linux2.6-ARMv7A-hf.so`, `libaptXHD-1.0.5-rel-linux2.6-ARMv7A-hf.so`, `libldacBTBC.so`, and `libsbc_enc.so` are shipped. `libBtMw` dynamic inventory did not show `libFraunhoferAAC`; AAC is not part of the requested codec list. |
| `tools\custom_dsp\libCustomDsp.so`: `dsp_process 0x50c5`, `dsp_process_interleaved 0x54fd`, `dsp_set_sample_rate 0x4d4d`; `libCustomDspHook.so`: `dsp_a2dp_write 0x9f1`, `a2dp_pcm_write 0xb29`, `snd_pcm_writei 0xb2d` | The hook creates a separate `a2dp_engine` and exposes `dsp_a2dp_write(format,rate,input,output,frames)`. It does **not** currently inject into the transmitter: `libBtTransmitterService.so` has no import for these symbols. `libCustomDsp.so` itself does not export `dsp_a2dp_write`; that wrapper is in the hook. The standalone `dsp_process` API is suitable for an explicit bridge. `DSP_S16_LE=0`, `DSP_S24_3LE=1`, `DSP_S32_LE=2`, `DSP_FLOAT_LE=3` in `custom_dsp.h`; do not confuse these with ALSA format enums. |

**IPC and route unknowns:** `BtTransmitterExHal::OnEvent` is an IPC socket event handler. `GetSocketName` copies a BSS global at `0x1e038`, not a literal filename. The actual runtime socket name, socket framing, and a stock PCM producer/consumer protocol were **not** verified. The `WriteSilent` loop demonstrates a component PCM send, not an external socket PCM write. The safest prototype is therefore an **in-process** bridge in the hagoromo27 daemon, with a new explicit mode and controlled call to the component vtable; if using a separate process, first log `GetSocketName`, inspect socket framing and establish PCM payload ownership. Do not assume a raw `send()` to a guessed socket name works. The no-ADB constraint means this investigation did not run a target to resolve it.

The `libBtTransmitterService` object is constructed with a `BtAvSrcComponentIf` instance; its vtable and `+0x2c` `SendData` were cross-checked against `libBtCompIf`. The event method can initiate streaming, but a bridge should use `StartStreaming`/`SetSoundStatus` explicitly and must avoid two writers. The receiver path in `libBtPlayerService`/`libaudiohal-a2dpsnksingletrack` is not a transmitter sink.

**Path B tradeoff:** lower implementation risk than inventing a Sony source HAL; still requires a small integration patch/bridge and UI coexistence policy. Keep custom DSP optional and stock FilterChain optional: DSP is independent from the encoder. For stock FilterChain, first prove a source-side route and processing gate; do not enable output `4` globally as a shortcut.

## 4. Latency and CPU

These are **estimates**, not device measurements. Buffer latency is not the same as requested period; a 10 ms period in a 500 ms buffer can still add hundreds of ms when the service prefill or an independent queue is present.

| Stage | Prototype target | Stock/unknown risk |
|---|---:|---|
| PC USB host scheduling + UAC capture | 2–10 ms (USB/host scheduling) | host and gadget packet cadence unmeasured |
| ALSA UAC buffer/period | 10–20 ms target, if safely reduced | stock `500 ms` buffer request; `10 ms` period; ring prefill separate |
| USB player/bridge queue | 0–10 ms if explicitly bounded | existing 500 ms prefill threshold; must not assume it disappears |
| DSP | 1–5 ms for 44.1/48 kHz blocks | custom filters, DSEE/Vinyl/stock chain, 192 kHz conversion and scheduling may add |
| LDAC/aptX/SBC encoding | 2–10 ms, codec-dependent | packet/codec frame alignment; negotiated settings unknown |
| BT middleware/controller/air and peer playback | 25–150 ms, often 50–150 ms | negotiated interval, retransmissions, receiver buffer, LDAC bitrate/ABR |
| **Total** | **about 40–195 ms** (typical planning range ~70–150 ms) | stock buffering can add ~500 ms or more; not lip-sync guaranteed |

PCM examples (stereo): 48 kHz × 4 bytes = `192,000 B/s`; 192 kHz × 4 bytes = `768,000 B/s`; 192 kHz × 8 bytes = `1,536,000 B/s`. At 48 kHz a 10 ms block is 480 stereo frames/1,920 bytes for 16-bit, 3,840 bytes for 32-bit. The preferred BT PCM size is capped at `0x2000` bytes in this code (fallback `0x1000`); do not interpret that as a fixed frame count. Use 44.1/48 kHz for SBC/aptX first; only claim 88.2/96 kHz LDAC if negotiated and measured, never assume 176.4/192 kHz passes through Bluetooth unchanged.

CPU: dual-core Cortex-A7 1.3 GHz has 2 cores, 200% aggregate at 100% per core. Planning estimate at 48 kHz stereo: USB/ring/IPC 3–10% of one core; modest custom EQ/filters 5–20%; codec/BT middleware 10–35%; UI/daemon overhead 5–15%. Sum ~23–80% of one core in the basic configuration, leaving headroom on a second core, but not proof of scheduler placement. Budget high-rate DSP, multiple stock effects, 192 kHz, thermal throttling or simultaneous UI/BT receiver separately; use a conservative <60–70% of one core for the audio thread as a prototype target. Measure `clock_gettime`, CPU/thread usage, underruns and thermal scaling. No benchmark or hardware data is claimed.

## 5. Implementation blueprint and acceptance

1. **Baseline/guardrails:** preserve hashes below and the stock updater; add a reversible mode flag (default off). Do not modify `A2dpSink`, `FilterInConfig` output `5`, or unrelated USB gadget setup.
2. **Prove coexistence first:** in an authorized device session, connect A2DP Source and enter USB DAC while logging `GetCurrentFuncMode`, current output, BT link state and `mtkbt`/USB gadget state; then reverse order. Observe whether UI, function manager, sound output or a service actually disconnects BT. No adb was run here.
3. **Capture owner:** keep `UsbAudioPlayerInhal`/`hw:4,0` as sole capture owner. Add a new producer mode, not a second `snd_pcm_open`. Feed a bounded SPSC queue; preserve UAC feedback. Expose negotiated rate/format and backpressure metrics. Start with 44.1/48 kHz stereo S16; support S32 conversion explicitly and avoid silently truncating 24-bit.
4. **Bridge:** in `hagoromo27`, provide an explicit mode in `BtTransmitterService`/`BtTransmitterExHal`; obtain BT source component instance, issue `SetSoundStatus`/`StartStreaming`, and send processed PCM via `BtAvSrcComponentIf::SendData` (`0xda4d`). If an external process is chosen, discover `GetSocketName` at runtime, framing and ownership before using IPC. Do not use `WriteSilent` as a second writer.
5. **DSP:** use `dsp_process` (or `dsp_process_interleaved`) on a dedicated engine and `dsp_set_sample_rate` on format change; avoid processing twice with the ALSA hook. For a prototype, `libCustomDsp` alone is sufficient; if stock FilterChain is required, add a proven source route separately. Preserve bypass and direct-source semantics.
6. **Codec:** use Sony `BtMw`/`BtCompIf` unchanged; verify connection and codec before writing. Start SBC; then LDAC/aptX HD/aptX as actually negotiated. No codec/ABR guarantees. aptX availability is not proof of negotiated aptX HD.
7. **Latency:** reduce/experiment with USB buffer/period and ring prefill only after measuring; retain an explicit maximum queue and graceful underflow policy. Do not lower the 500 ms prefill blindly, because it also protects startup and USB feedback.
8. **Validation:** test USB disconnect/reconnect, BT reconnect, stop/start, USB output at 44.1/48/88.2/96/176.4/192 kHz, DSD, output routing, simultaneous stock playback, silence/underrun handling, thermal throttling, and 30+ minute soak. Confirm output is DSP-processed and not local/USB playback duplicated. Use an external loopback/impulse to measure end-to-end delay and packet counters/negotiated codec from the BT stack.

## Reproduce and artifact identities

From repository root (read-only; Python `-B` avoids bytecode writes):

```powershell
python -B tools\firmware_analysis\usb_to_bt_tx\inspect_usb_bt_tx.py libUsbDeviceAudioPlayerService.so syms "UsbAudioPlayer|snd_pcm"
python -B tools\firmware_analysis\usb_to_bt_tx\inspect_usb_bt_tx.py libUsbDeviceAudioPlayerService.so dis 0x17a10 0x17a60
python -B tools\firmware_analysis\usb_to_bt_tx\inspect_usb_bt_tx.py libBtTransmitterService.so stringrefs 0x3d30 0x17ca8 0x1aa6b
python -B tools\firmware_analysis\usb_to_bt_tx\inspect_usb_bt_tx.py libBtTransmitterService.so dis 0xa348 0xa3e8
python -B tools\firmware_analysis\usb_to_bt_tx\inspect_usb_bt_tx.py libBtMw.so syms "AvSrcRequestSendData|AvSrcEncoderInit"
python -B tools\firmware_analysis\usb_to_bt_tx\inspect_usb_bt_tx.py libSoundServiceFw.so dis 0x106990 0x106a3c
python -B tools\firmware_analysis\usb_to_bt_tx\inspect_usb_bt_tx.py HgrmMediaPlayerApp stringrefs 0x390c0 0x3a76f4 0x3ecb30
```

Python 3.12, pyelftools 0.33 and Capstone 5.0.7 were used. REA opened `libBtTransmitterService.so` and confirmed SHA-256/ARM ELF, but native deep analysis was unavailable on this Windows host: Ghidra P0 explicitly rejects ELF ARM; Hopper is unsupported here and IDA/Kuna were not configured. The existing Ghidra text reports were used as corroboration; `usb_stream_path.txt`, `usb_capture_params.txt`, `uac_alsa_params.txt`, and `m1_bt_dsp\M1_ANALYSIS.md` were read. The companion script performs read-only ELF/Capstone inspection and does not require REA.

| Artifact | SHA-256 |
|---|---|
| `HgrmMediaPlayerApp` | `060113187ae47c839af6b2388d286bae46f411ffe8721f15a48424cf204725dc` |
| `libUsbDeviceAudioPlayerService.so` | `74104e607680c709de853e61765aa2e1d2b1ac48db44c916733944bf2123f756` |
| `libaudiohal-uacalsasingletrack.so` | `dbe29ca1f1a9943015bc86986b422addac1ffa1301253117784ede3537516406` |
| `libSoundServiceFw.so` | `ad2dbc8a3a7eb3c1064b7a7fd52221e1b5f23104796b934278cd4bb8a5ef2cf0` |
| `libBtTransmitterService.so` | `2f445f6eae07ca448e74a4018fb25ea5805f35d0a8fe59a4bd5761deb33a8768` |
| `libBtMw.so` | `4d07f1c1080135253be96868a25ae7e6ae7694d73999a0a424d45f8081e1ef2e` |
| `libBtCommonService.so` | `008289c8562195510eded8460390c88c634d46aec2ac2739ede4531b8d1176cb` |
| `tools\custom_dsp\libCustomDsp.so` | `53bd6dbb7be7413e6f47f64e0b2c6097b40494079e6abbd84e18d8780a9f860d` |
| `tools\custom_dsp\libCustomDspHook.so` | `6e015f37c7c0d1f51a0c38915cbc1b2f171d13675d36ff83462b0d044987b77d` |

Open items: exact UI higher-level disconnect triggers (indirect Qt/vtable paths), runtime socket name/framing, actual source-side sound routing, negotiated sample rates/codecs, ALSA period and buffer, CPU, RF coexistence and latency. No claim of complete code-coverage or runtime verification is made.
