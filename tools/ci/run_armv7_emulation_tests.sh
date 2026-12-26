#!/usr/bin/env bash
set -euo pipefail

root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "$root"

cc=arm-linux-gnueabihf-gcc
sysroot=/usr/arm-linux-gnueabihf
qemu="${QEMU_ARM:-$(command -v qemu-arm || command -v qemu-arm-static || true)}"
if [[ ! -x "$qemu" || ! -r "$sysroot/lib/ld-linux-armhf.so.3" ]]; then
    echo "Install qemu-user-static and libc6-dev-armhf-cross, or use Dockerfile.armv7hf." >&2
    exit 1
fi
dsp="$root/tools/custom_dsp"
ci="$root/tools/ci"
vfs="$root/tools/ogg_opus_vfs"
build_flags=(-std=c99 -Wall -Wextra -Werror -pedantic -O2 -mcpu=cortex-a7
    -mfpu=neon-vfpv4 -mfloat-abi=hard -D_GNU_SOURCE -D_TIME_BITS=32 -D_FILE_OFFSET_BITS=32)

if [[ "${1:-}" == --build ]]; then
    : "${LIBSOXR_DIR:?set LIBSOXR_DIR to the ARMv7-hf libsoxr installation}"
    : "${CODECS_DIR:?set CODECS_DIR to the ARMv7-hf codec installation}"
    test -f "$LIBSOXR_DIR/lib/libsoxr.a"
    make -C "$dsp" armv7-hf LIBSOXR_DIR="$LIBSOXR_DIR"
    make -C tools/logwrapper armv7-hf
    make -C "$vfs" armv7-hf CODECS_DIR="$CODECS_DIR"
elif (( $# )); then
    echo "Usage: $0 [--build]" >&2
    exit 2
fi

/usr/bin/python3 "$dsp/tests/verify_arm_abi.py"
/usr/bin/python3 "$dsp/tests/verify_arm_abi.py" ../logwrapper/logwrapper
/usr/bin/python3 "$dsp/tests/verify_arm_abi.py" \
    ../ogg_opus_vfs/libOggOpusVfs.so ../ogg_opus_vfs/tests/test_ogg_opus_vfs_arm

work="$root/.armv7-ci.$$"
(umask 077; mkdir -- "$work")
reports=(/tmp/custom_dsp_chain.json /tmp/custom_dsp_chain_bt.json
    /tmp/custom_dsp_sony_eq10.state /tmp/v221_bt_info.json
    /tmp/custom_dsp_chain.json.tmp /tmp/custom_dsp_chain_bt.json.tmp /tmp/custom_dsp_sony_eq10.state.tmp
    /tmp/custom_dsp_bt_bits /tmp/custom_dsp_bt_bits.tmp /tmp/custom_dsp_vfs_codec.json)
trap 'rm -rf -- "$work"' EXIT
for report in "${reports[@]}"; do
    if [[ -e "$report" || -L "$report" ]]; then
        echo "$report already exists; run in a clean container or CI runner" >&2
        exit 1
    fi
done
trap 'rm -rf -- "$work"; rm -f -- "${reports[@]}"' EXIT
cd "$work"
mkdir tests

emulate() {
    QEMU_CPU=cortex-a7 timeout --kill-after=2s 20s "$qemu" -cpu cortex-a7 -L "$sysroot" "$@"
}

preload() {
    emulate -E LD_LIBRARY_PATH="$dsp:$work" -E LD_BIND_NOW=1 \
        -E LD_PRELOAD="$dsp/libCustomDspHook.so" -E CUSTOM_DSP_CONFIG="$work/custom_dsp.ini" "$@"
}

echo '::group::Layer 1: Cortex-A7 DSP and raw ARM EABI syscalls'
printf '[DSP]\nusb_to_bt=1\n' > custom_dsp.ini
preload "$dsp/tests/test_custom_dsp_arm" | tee dsp-test.log
grep -Fq 'SRConv max absolute error:' dsp-test.log
grep -Fx 'custom DSP tests: PASS' dsp-test.log

# These are native children, so QEMU need not rely on binfmt_misc for guest execve.
logwrapper="$root/tools/logwrapper/logwrapper"
emulate "$logwrapper" /bin/true
status=0
emulate "$logwrapper" /bin/sh -c 'echo "$1" | tee logwrapper-child.txt; exit 23' \
    sh 'ARM logwrapper argv' || status=$?
[[ "$status" == 23 && "$(cat logwrapper-child.txt)" == 'ARM logwrapper argv' ]]
status=0
emulate "$logwrapper" "$work/no-such-command" || status=$?
[[ "$status" == 255 ]]
echo 'ARMv7 logwrapper: PASS'

# Test ARMv7 uac2_kpatch against a synthetic 4096-byte kernel page and mock kallsyms.
/usr/bin/python3 - "$work/uac2_page.bin" "$work/kallsyms.txt" <<'PY'
import struct, sys
from pathlib import Path
page = bytearray(4096)
for off, word in ((0x034, 0xe5c02200), (0x0d8, 0xe5c02200), (0x1c8, 0xe5c03200), (0x228, 0xe3a05f87)):
    struct.pack_into("<I", page, off, word)
Path(sys.argv[1]).write_bytes(page)
Path(sys.argv[2]).write_text("c0534eb4 t afunc_setup\nc05351e4 t uac2_set_complete\n", encoding="ascii")
PY
status=0
emulate -E UAC2_KPATCH_KALLSYMS="$work/kallsyms.txt" -E UAC2_KPATCH_MEM="$work/uac2_page.bin" \
    -E UAC2_KPATCH_OFFSET=0 "$dsp/uac2_kpatch" --check || status=$?
[[ "$status" == 2 ]]
emulate -E UAC2_KPATCH_KALLSYMS="$work/kallsyms.txt" -E UAC2_KPATCH_MEM="$work/uac2_page.bin" \
    -E UAC2_KPATCH_OFFSET=0 "$dsp/uac2_kpatch"
emulate -E UAC2_KPATCH_KALLSYMS="$work/kallsyms.txt" -E UAC2_KPATCH_MEM="$work/uac2_page.bin" \
    -E UAC2_KPATCH_OFFSET=0 "$dsp/uac2_kpatch" --check
emulate -E UAC2_KPATCH_KALLSYMS="$work/kallsyms.txt" -E UAC2_KPATCH_MEM="$work/uac2_page.bin" \
    -E UAC2_KPATCH_OFFSET=0 "$dsp/uac2_kpatch" --revert
status=0
emulate -E UAC2_KPATCH_KALLSYMS="$work/kallsyms.txt" -E UAC2_KPATCH_MEM="$work/uac2_page.bin" \
    -E UAC2_KPATCH_OFFSET=0 "$dsp/uac2_kpatch" --check || status=$?
[[ "$status" == 2 ]]
echo 'ARMv7 uac2_kpatch: PASS'
echo '::endgroup::'

echo '::group::Layer 2: RTLD_LOCAL ARMv7 service mocks and telemetry'
"$cc" "${build_flags[@]}" -fPIC -shared "$ci/mock_service.c" -DMOCK_CONNMGR \
    -Wl,-soname,libConnMgrService.so -o libConnMgrService.so
"$cc" "${build_flags[@]}" -fPIC -shared "$ci/mock_service.c" \
    -Wl,-soname,libSoundServiceFw.so -o libSoundServiceFw.so
"$cc" "${build_flags[@]}" -fPIC -shared "$ci/mock_service.c" -DMOCK_A2DP_HAL \
    -Wl,-soname,libaudiohal-a2dpsnksingletrack.so -o libaudiohal-a2dpsnksingletrack.so
"$cc" "${build_flags[@]}" -fPIC -shared "$ci/mock_service.c" -DMOCK_BLUEANGEL \
    -Wl,-soname,libbluetooth.blueangel.so -o libbluetooth.blueangel.so
"$cc" "${build_flags[@]}" -fPIC -shared "$dsp/tests/mock_alsa.c" \
    -Wl,-soname,libasound.so -Wl,--version-script="$dsp/tests/mock_alsa.map" -o libasound.so
"$cc" "${build_flags[@]}" -fPIC -shared "$dsp/tests/mock_bt.c" \
    -Wl,-soname,libBtMw.so -o libBtMw.so
"$cc" "${build_flags[@]}" -I"$dsp/tests" "$ci/test_armv7_services.c" "$dsp/tests/arm_start.c" \
    -L"$dsp/stubs" -Wl,--wrap=__libc_start_main -ldl -o test_armv7_services
/usr/bin/python3 "$dsp/tests/verify_arm_abi.py" "$work/test_armv7_services"
# DSP self-tests may use the working directory for their own config fixtures.
printf '[DSP]\nusb_to_bt=1\n' > custom_dsp.ini
preload "$work/test_armv7_services"
/usr/bin/python3 - "${reports[0]}" "${reports[1]}" <<'PY'
import json
import sys
from pathlib import Path

for filename, rate, route in zip(sys.argv[1:], (44100, 48000), ("3.5mm Wired", "Bluetooth A2DP")):
    report = json.loads(Path(filename).read_text(encoding="utf-8"))
    expected = {
        "active": True, "sample_rate": rate, "route": route, "channels": 2,
        "sys_seen": True, "sys_dsee": "DSEE AI", "sys_eq_enabled": True,
    }
    for key, value in expected.items():
        if report[key] != value:
            raise SystemExit(f"{filename}: {key}={report[key]!r}; expected {value!r}")
    if report["sys_eq10_db"] != [2.0] + [0.0] * 9:
        raise SystemExit(f"{filename}: wrong observed EQ gains: {report['sys_eq10_db']}")
    print(f"{filename}: PASS ({route}, {rate} Hz, 2 channels, observed system DSP)")
PY
echo '::endgroup::'

echo '::group::Layer 3: Cortex-A7 Virtual-FLAC VFS (.opus & .ogg)'
mkdir vfs
(
    cd vfs
    emulate -0 PlayerService -E LD_BIND_NOW=1 -E LD_PRELOAD="$vfs/libOggOpusVfs.so" \
        -E CUSTOM_DSP_CONFIG="$PWD/custom_dsp.ini" "$vfs/tests/test_ogg_opus_vfs_arm" |
        tee vfs-test.log
    grep -Fx 'FLAC synthesizer: PASS' vfs-test.log
    grep -Fx 'Virtual FLAC VFS: PASS' vfs-test.log
)
echo '::endgroup::'
