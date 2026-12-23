# Custom DSP (Milestone 3)

Dependency-free C99 stereo PCM engine. The core links only to platform C
libraries (`libm`, `libpthread`, `librt`, `libdl`). The Linux configuration
watcher and hotkey monitor use POSIX threads; the shim loads the ALSA and
Bluetooth symbols at runtime.

The transmitter shim publishes `/tmp/v221_bt_info.json` atomically with mode
`0644`. A service-local worker uses an in-memory counter of successful A2DP
packet calls to detect activity and handles all file I/O. It publishes
on format/activity changes and every two seconds while streaming so the UI can
discard stale activity after a service stops.

Live signal-path snapshots are published separately: `SoundServiceFw` writes
`/tmp/custom_dsp_chain.json` from its configuration watcher, and
`BtTransmitterService` writes `/tmp/custom_dsp_chain_bt.json` from its Bluetooth
worker. The workers replace the snapshots atomically on changes and refresh the
last-audio timestamp about once a second during playback. `updated_ms` is
monotonic; an idle route means no frames were accepted in the preceding three
seconds. Wired SRC telemetry reports the rates and backend of the last successful
conversion, including fallback from libsoxr to the original converter.

Both snapshots include `usb_in`, which is true when the USB DAC capture stream
is running. The telemetry workers sample the capture status outside the audio
callbacks. Both snapshots also include the last observed Sony DSP settings under `sys_*`.
The shim mirrors Sony's 10-band EQ independently of custom PEQ and Walkman
tuning, and sends neutral gains to Sony's EQ while Custom DSP is active.
The wired engine picks up changes on its next buffer with a 50 ms crossfade;
the Bluetooth worker syncs gains every 250 ms without packet-path file reads.
`sys_eq10_db` lists the ten Sony slider gains in dB. Bluetooth uses the wired
service's reported settings when it hasn't seen a local `SetParams`.
`sys_seen` distinguishes observed settings from defaults; `sys_last_param`
contains up to 96 printable ASCII characters for on-device verification.

## Build

```sh
make host-test                            # Windows/MSYS2 UCRT64 GCC
make linux-test                           # ALSA/Bluetooth loader integration mocks
make armv7-hf                            # arm-linux-gnueabihf-gcc
make armv7-hf ARM_CC=/path/to/arm-linux-gnueabihf-gcc
make armv7-hf LIBSOXR_DIR=/path/to/arm-soxr
make linux-test HOST_SOXR=1               # libsoxr development package and pkg-config
make arm-verify                           # Python pyelftools ABI check
```

`armv7-hf` emits `libCustomDsp.so` (core) and `libCustomDspHook.so` (optional
ALSA/Bluetooth/resampler `LD_PRELOAD` shim), plus `tests/test_custom_dsp_arm` linked against the
core. Push the executable and `libCustomDsp.so` together to the same directory
on the device, or retain the build's `tests/` layout. Both libraries are built
with ARMv7-A, NEON-VFPv4 and hard-float.
The portable biquad recurrence uses double precision. ARMv7 NEON vectorizes
the steady stereo S16 path, keeping low-frequency sections in double precision.
The ARM compiler is not bundled with the host test.
The ARM ABI targets the NW-A40's glibc 2.15. Build-only stubs keep pthread,
dynamic loader, and `clock_gettime` imports bound to the original
`libpthread.so.0`, `libdl.so.2`, and `librt.so.1` at `GLIBC_2.4`, even with
newer sysroots. Never package, install, or load anything from `stubs/` on the
device; the firmware supplies the real libraries. `arm-verify` checks the
version requirements and the provider of each such import in all three ARM ELFs.
When adding a pthread import, update the pthread stub source, version script, and
verifier's expected-provider table together.

For the optional HQ/VHQ resampler, `LIBSOXR_DIR` must contain `include/soxr.h`
and `lib/libsoxr.a`. For ARM, build that archive as position-independent code
without OpenMP, using a firmware-compatible toolchain/sysroot, and verify the
result with `make arm-verify`. Set `LIBSOXR_HOST_DIR` for a host archive in the
same layout. Without libsoxr, the resampler always uses the existing Sony path.

### Sony sample-rate conversion

The MrWalkman A50-port ELFs both call the unversioned, default-visible
`SRConv_RateConvert` export through an `R_ARM_JUMP_SLOT`. Neither ELF has
`DT_SYMBOLIC` or `DF_SYMBOLIC`.

| Library | Thumb symbol | Internal call | ARM PLT entry | GOT slot |
| --- | --- | --- | --- | --- |
| `libSoundServiceFw.so` | `0x148c21` | `BLX` at `0x10c38e` | `0x5c720` | `0x2bee20` |
| `libaudiohal-a2dpsnksingletrack.so` | `0x29901` | `BLX` at `0x2acea` | `0x13a60` | `0x30fd4` |

Bluetooth's `0x29c9d` is `SRConv_RateConvertFlush`, called at `0x2aec8`
through PLT `0x13a6c`. Flush stays in Sony's library. The hook shares Sony's
152-byte ARM state so that init, conversion, and flush see the same history.
The ABI passes input and output PCM pointers, signed input-frame count, an
output-frame count pointer, and the state pointer; the return value is status.

The state holds the reduced ratio at `0x08/0x0c`, channel count at `0x10`,
filter half-length/padded taps/history length at `0x18/0x1c/0x20`,
carried phase and scaled input count at `0x2c/0x30`, maximum input and filter
mode at `0x34/0x38`, input/output callbacks at `0x54/0x58`, and forward/NEON
coefficient tables at `0x68/0x90`. The two channel slots for each of the
delay, input, and output planes start at `0x70`, `0x78`, and `0x80`.
These are sliding delay lines, not ring buffers.

Every output advances by the reduced downsampling step; a phase wrap advances
the input index by one extra sample. A short block can produce no output.
After each block, the converter compacts each channel's history and saves the
phase for the next call. The equal-rate path only calls the original PCM
callbacks. Mode 2 instead uses two coefficient phases per output.

The original VFP path starts each eight-tap block with a rounded multiply,
then accumulates with fused multiply-add. The NEON path uses the original
reverse rows and non-fused four-lane MAC, with the original lane reduction.
`SRConv_Init` pads the rows to eight taps, so there is no separate scalar tap
tail to process. The two paths need not round identically to each other;
the host test checks their mathematical agreement on padded odd-length and
even-length filters. Static PLT verification does not exercise device loading.

## API and integration

Include `custom_dsp.h`; create an engine with `dsp_create(sample_rate)`.
Call `dsp_config_init`, edit `dsp_config`, then `dsp_set_config`. The initial
engine is bypassed until a config is applied. `dsp_process` accepts interleaved
stereo `DSP_S16_LE`, `DSP_S24_3LE`, `DSP_S24_LE` (low 24 bits of a four-byte
container), `DSP_S32_LE`, or `DSP_FLOAT_LE`. It supports in-place processing. Floating
input/output is normalized to `[-1, 1]`; integer formats are signed, full-scale.
The engine never allocates or locks in `dsp_process`; it reads immutable
published configuration snapshots and keeps filter state in preallocated slots.
Control-side config operations are serialized; use one audio-thread owner for
each engine and serialize `dsp_set_sample_rate`/`dsp_reset` with processing.
Destroy an engine only after its watcher and audio thread have stopped.

`dsp_set_bypass` crossfades for 50 ms. `dsp_set_direct_source` and
`dsp_set_native_dsd` are immediate, bit-perfect wired-path overrides;
Bluetooth PCM uses a separate engine in the shim and remains DSP-capable.
`dsp_set_replaygain_tags` accepts the parsed tags; no tags means fallback gain.
`dsp_parse_tags` accepts FLAC, ID3v2, Ogg/Opus and M4A/ALAC buffers; pass
`"flac"`, `"mp3"`, `"ogg"`, `"opus"`, `"m4a"` or `NULL` to auto-detect.
`dsp_parse_tags_file` and `dsp_parse_config_file` accept file paths.

The shim intercepts `snd_pcm_writei` and resolves the real writer from the
loaded ALSA library, including when the wired HAL loads it locally. It uses
the `ALSA_0.9.0rc4` hardware-parameter getters and refreshes the cached format
after `snd_pcm_hw_params` or `snd_pcm_close`. Wired and USB DAC stereo PCM
are processed, including USB DAC S16_LE, S24_LE and S32_LE. Native
DSD_U32_LE, unsupported formats, non-stereo streams and unverified parameters
pass through untouched. `dsp_alsa_configure` can supply known parameters explicitly.

The Bluetooth shim intercepts `BtMwAvSrcRequestSetSoundStatus` and
`BtMwAvSrcRequestSendData`. It processes stereo PCM before codec encoding.
The existing S16_LE path supports 44.1, 48, 88.2 and 96 kHz.
With `ldac_24bit=1` (default), the A2DP HAL advertises S32_LE and the
transmitter keeps that format for LDAC. Other codecs receive rounded,
saturated S16_LE after DSP processing. Wired and USB HAL capabilities are
unchanged.
Stereo PCM is sent in chunks of at most 8192 bytes and stops on a transport error.
Mono, malformed buffers and unsupported rates are forwarded unchanged.
`dsp_a2dp_write` also supports explicit processing.

`dsp_alsa_set_direct_source`, `dsp_alsa_set_native_dsd` and
`dsp_alsa_toggle_bypass` control the shim's wired engine. Both service engines
watch `CUSTOM_DSP_CONFIG` (default `/WALKMAN/DSP/custom_dsp.ini`). The M2
wrapper preloads `libCustomDspHook.so` in `SoundServiceFw` and
`BtTransmitterService` only, with separate boot counters; the hook's `RUNPATH`
locates the adjacent core.

For USB DAC to Bluetooth A2DP, preload the hook in `FuncMgrServiceFw` as well.
When `usb_to_bt` is enabled, the mode-switch hook allows Bluetooth output
alongside USB DAC input and leaves the original rules untouched. The mode
switch does not start a DSP engine or worker in `FuncMgrServiceFw`; audio
processing stays in the Bluetooth transmitter.

## Config and hotkeys

`dsp_config_watch(path, engine)` polls mtime/size in a low-frequency Linux
background thread (250 ms). Other platforms may call `dsp_config_poll`
periodically from a control thread. Invalid files preserve the last good
configuration. Each successful reload builds the settings from defaults and the INI.
AutoEQ `.txt` parsing resets the EQ filters and reads `Preamp:` and
`Filter N: ON PK/LSC/HSC/LP/HP Fc ... Hz Gain ... dB Q ...`.
With `preset=filename.txt`, it reads those values from the named file next to the
INI, falling back to the other device DSP directory. `preset=none` selects
the inline filters. A missing preset also uses the inline filters, allowing
bypass and other controls to continue working. The shim publishes a sorted
list of up to 64 available names to `/tmp/custom_dsp_presets.txt`.
Example `/WALKMAN/DSP/custom_dsp.ini`:

```ini
[DSP]
eq=on
preset=none
auto_preamp=on
tuning=off
resampler=neon
resampler_phase=linear
usb_to_bt=1
ldac_24bit=1
preamp=-2
manual_preamp=0
balance=0
limiter=on
crossfeed=default
replaygain=track
prevent_clipping=on
fallback_gain=0
Filter 1: ON PK Fc 100 Hz Gain 3 dB Q 1.2
Filter 2: ON HSC Fc 8000 Hz Gain -2 dB Q 0.71
```

For mode switches, `usb_to_bt` is read from the first readable INI: the
`CUSTOM_DSP_CONFIG` override, `/contents/WALKMAN/DSP/custom_dsp.ini`, or
`/data/custom_dsp/custom_dsp.ini`. The default is `1` when no file or key is
present. Set `usb_to_bt=0` to keep Sony's original routing rules.
`ldac_24bit` uses the same INI lookup. Set `ldac_24bit=0` to use the stock
Bluetooth sample width. Reconnect Bluetooth after changing this setting so
the HAL and encoder renegotiate the format.

Crossfeed presets: `off`, `default` (700 Hz / 4.5 dB), `chu_moy`
(700 Hz / 6 dB), `jan_meier` (650 Hz / 9.5 dB), or `custom` with `cutoff`
and `feed`. Balance uses dB attenuation (`-12` to `12`): negative attenuates
right, positive attenuates left. ReplayGain modes are `off`, `track`, `album`.
EQ auto-preamp scans 20 Hz–20 kHz and adds conservative headroom for the active
`tuning` (`off`, `wm1a`, `wm1z`, `dmpz1`). Tuning is independent of EQ and
presets. Manual preamp is additional. The limiter is always backed by hard
PCM clipping guards. `resampler=soxr_hq` or `soxr_vhq` selects optional libsoxr
with `resampler_phase=linear` or `min_phase`; `neon` retains the stock path.

The HOLD monitor is disabled by default. To opt in, set `CUSTOM_DSP_HOTKEY=1`
in SoundServiceFw's launch environment. Start with HOLD off and slide the switch **ON → OFF → ON → OFF**
within 3 seconds. The final OFF toggles DSP bypass once, leaving the player
unlocked. No volume or playback buttons are needed; a single lock/unlock cycle
doesn't toggle bypass.

`dsp_hotkey_start(callback, context)` passively reads Sony's `icx_key` input
device. It doesn't grab or inject events, so the stock HOLD switch and buttons
keep their normal behavior, even if the monitor stops. The callback can call
`dsp_alsa_toggle_bypass` from the shim (or `dsp_set_bypass` on its engine).
