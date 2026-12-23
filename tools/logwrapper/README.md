# Minimal C99 `logwrapper` Drop-In Replacement

100% behavior-compatible, pure-C99 replacement for Sony's `/bin/logwrapper` on NW-A40/A50 (`ARMv7-hf`).

## Why
Sony's shipped `/bin/logwrapper` (9,804 bytes) links 10 shared libraries (`libglibc_bridge.so`, `libcxxrt.so.1`, `libdl.so.2`, `libc.so.6`, `ld-linux-armhf.so.3`, `librt.so.1`, `libpthread.so.0`, `libc++.so.1`, `libm.so.6`, `libgcc_s.so.1`) with `BIND_NOW`. Across the 28+ resident `hagodaemon` services in `init.hagoromo.rc`, this adds ~20–25 MB of RSS overhead.

This replacement links **only `libc.so.6`** (`GLIBC_2.4` max, no `BIND_NOW`, no `libpthread`, no C++ runtime).

## Verified Behavior (from `/bin/logwrapper` decompilation)
- **CLI**: `logwrapper [-d] BINARY [ARGS ...]` (only `-d` is supported; `strncmp(argv[1], "-d", 2) == 0`).
- **PTY**: Opens `/dev/ptmx`, calls `grantpt`/`unlockpt`/`ptsname`; child opens slave PTY and `dup2`s `stdout` (1) and `stderr` (2) before `execvp`.
- **Logging**: Writes directly to `/dev/log/main` (or `/dev/log/radio` for `RIL*`, `HTC_RIL`, `AT`, `GSM`, `STK`, `CDMA`, `PHONE`, `SMS`) via `writev` with `ANDROID_LOG_INFO` (tag = basename of `BINARY`).
- **Signals & Exit**: Drops parent `gid`/`uid` to `1003` (`AID_LOG`), forwards `SIGHUP`/`SIGTERM`/`SIGINT` to child, propagates non-zero `WEXITSTATUS`, or triggers `SIGSEGV` at fault address `status` when `-d` is set.

## Build & Test
```sh
# Host unit tests (Windows MSYS2 or Linux)
make host-test

# Cross-compile for NW-A40/A50 (ARMv7-hf)
make armv7-hf

# From the repository root, verify the release ABI
python tools/custom_dsp/tests/verify_arm_abi.py ../logwrapper/logwrapper
```

The M2 installer automatically uses the built binary when present. See the
[on-device integration guide](../firmware_analysis/m2_integration/README.md)
for preflight, status and rollback.
