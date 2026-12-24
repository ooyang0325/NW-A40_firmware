#!/system/bin/sh
# Per-service LD_PRELOAD wrapper for Sony NW-A40 (MrWalkman A50-port)
# Replaces /system/vendor/sony/bin/hagodaemon -> hagodaemon.real
# Injects libCustomDspHook.so into SoundServiceFw, BtTransmitterService, and FuncMgrServiceFw,
# and libOggOpusVfs.so into MediaStoreService / PlayerService.

HAGO_ROOT="${CUSTOM_DSP_ROOT:-}"
REAL_BIN="${HAGO_ROOT}/system/vendor/sony/bin/hagodaemon.real"
HOOK_LIB="${HAGO_ROOT}/system/vendor/sony/lib/libCustomDspHook.so"
KILL_CONTENTS="${HAGO_ROOT}/contents/custom_dsp_off"
STATE_DIR="${HAGO_ROOT}/data/custom_dsp"
KILL_DATA="${STATE_DIR}/disabled"
BOOTCOUNT_FILE="${STATE_DIR}/bootcount"
SERVICE_DISABLED="$KILL_DATA"
CFG_CONTENTS="${HAGO_ROOT}/contents/WALKMAN/DSP/custom_dsp.ini"
CFG_DATA="${STATE_DIR}/custom_dsp.ini"
MAX_BOOT_FAILS=3
WATCHDOG_DELAY="${CUSTOM_DSP_WATCHDOG_SEC:-10}"

# appmgrservice (hagoromo2) starts HgrmMediaPlayerApp with inherited env.
# Qt 5.3.2 handles local XHR without gates; newer ports can honor these flags.
dsp_service=
is_app_manager=0
for arg in "$@"; do
    case "$arg" in
        SoundServiceFw)
            dsp_service=sound
            ;;
        BtTransmitterService)
            dsp_service=bt
            ;;
        FuncMgrServiceFw)
            dsp_service=funcmgr
            ;;
        UsbDeviceAudioPlayerService)
            dsp_service=usbdac
            ;;
        MediaStoreService|PlayerService)
            dsp_service=mediaplayer
            ;;
        appmgrservice|HgrmMediaPlayerApp)
            is_app_manager=1
            ;;
    esac
done

if [ -z "$dsp_service" ] || [ "$is_app_manager" -eq 1 ]; then
    unset LD_PRELOAD
    if [ "$is_app_manager" -eq 1 ]; then
        export QML_XHR_ALLOW_FILE_READ=1 QML_XHR_ALLOW_FILE_WRITE=1
        export QSG_ATLAS_WIDTH=2048 QSG_ATLAS_HEIGHT=2048 QSG_ATLAS_SIZE_LIMIT=1024
    fi
    exec "$REAL_BIN" "$@"
fi

if [ "$dsp_service" = bt ]; then
    BOOTCOUNT_FILE="${STATE_DIR}/bootcount_bt"
    SERVICE_DISABLED="${STATE_DIR}/disabled_bt"
    (
        for pid in $(busybox pidof mtkbt); do
            busybox chrt -f -p 45 "$pid" || true
        done
    ) </dev/null >/dev/null 2>&1 &
elif [ "$dsp_service" = funcmgr ]; then
    BOOTCOUNT_FILE="${STATE_DIR}/bootcount_funcmgr"
    SERVICE_DISABLED="${STATE_DIR}/disabled_funcmgr"
elif [ "$dsp_service" = usbdac ]; then
    BOOTCOUNT_FILE="${STATE_DIR}/bootcount_usbdac"
    SERVICE_DISABLED="${STATE_DIR}/disabled_usbdac"
elif [ "$dsp_service" = mediaplayer ]; then
    HOOK_LIB="${HAGO_ROOT}/system/vendor/sony/lib/libOggOpusVfs.so"
    BOOTCOUNT_FILE="${STATE_DIR}/bootcount_mediaplayer"
    SERVICE_DISABLED="${STATE_DIR}/disabled_mediaplayer"
fi

# Kill-switch checks
if [ -e "$KILL_CONTENTS" ] || [ -e "$KILL_DATA" ] || [ -e "$SERVICE_DISABLED" ]; then
    unset LD_PRELOAD
    exec "$REAL_BIN" "$@"
fi

# Fail-safe if hook library is missing
if [ ! -f "$HOOK_LIB" ]; then
    unset LD_PRELOAD
    exec "$REAL_BIN" "$@"
fi

# Atomic bootcount guard (max 3 consecutive failures -> auto-disable)
mkdir -p "$STATE_DIR" 2>/dev/null
COUNT=0
if [ -f "$BOOTCOUNT_FILE" ]; then
    read -r COUNT < "$BOOTCOUNT_FILE" 2>/dev/null || COUNT=0
fi
case "$COUNT" in
    ''|*[!0-9]*) COUNT=0 ;;
esac

if [ "$COUNT" -ge "$MAX_BOOT_FAILS" ]; then
    printf 'auto-disabled after %s consecutive failures\n' "$COUNT" > "${SERVICE_DISABLED}.tmp.$$" 2>/dev/null && \
        mv "${SERVICE_DISABLED}.tmp.$$" "$SERVICE_DISABLED" 2>/dev/null
    unset LD_PRELOAD
    exec "$REAL_BIN" "$@"
fi

NEXT=$((COUNT + 1))
printf '%s\n' "$NEXT" > "${BOOTCOUNT_FILE}.tmp.$$" 2>/dev/null && \
    mv "${BOOTCOUNT_FILE}.tmp.$$" "$BOOTCOUNT_FILE" 2>/dev/null

# Reset this service's bootcount once it stays alive past WATCHDOG_DELAY seconds.
# Close/redirect stdio so Android logwrapper does not wait on pipe EOF.
(
    TARGET_PID=$$
    sleep "$WATCHDOG_DELAY"
    if kill -0 "$TARGET_PID" 2>/dev/null; then
        printf '0\n' > "${BOOTCOUNT_FILE}.tmp.$TARGET_PID" 2>/dev/null && \
            mv "${BOOTCOUNT_FILE}.tmp.$TARGET_PID" "$BOOTCOUNT_FILE" 2>/dev/null
    fi
) </dev/null >/dev/null 2>&1 &

if [ -f "$CFG_CONTENTS" ]; then
    DSP_CFG="$CFG_CONTENTS"
elif [ -f "$CFG_DATA" ]; then
    DSP_CFG="$CFG_DATA"
else
    DSP_CFG="$CFG_CONTENTS"
fi

if [ -n "${LD_PRELOAD:-}" ]; then
    export LD_PRELOAD="${HOOK_LIB}:${LD_PRELOAD}"
else
    export LD_PRELOAD="${HOOK_LIB}"
fi
export CUSTOM_DSP_CONFIG="$DSP_CFG"

SYSOPT_BIN="${HAGO_ROOT}/system/vendor/sony/bin/custom_dsp_sysopt.sh"
if [ "$dsp_service" = sound ] && [ -x "$SYSOPT_BIN" ]; then
    "$SYSOPT_BIN" </dev/null >/dev/null 2>&1 &
fi

exec "$REAL_BIN" "$@"
