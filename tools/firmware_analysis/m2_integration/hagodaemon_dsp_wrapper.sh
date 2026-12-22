#!/system/bin/sh
# Per-service LD_PRELOAD wrapper for Sony NW-A40 (MrWalkman A50-port)
# Replaces /system/vendor/sony/bin/hagodaemon -> hagodaemon.real
# Injects libCustomDspHook.so ONLY into SoundServiceFw, with atomic boot-guard.

HAGO_ROOT="${CUSTOM_DSP_ROOT:-}"
REAL_BIN="${HAGO_ROOT}/system/vendor/sony/bin/hagodaemon.real"
HOOK_LIB="${HAGO_ROOT}/system/vendor/sony/lib/libCustomDspHook.so"
KILL_CONTENTS="${HAGO_ROOT}/contents/custom_dsp_off"
STATE_DIR="${HAGO_ROOT}/data/custom_dsp"
KILL_DATA="${STATE_DIR}/disabled"
BOOTCOUNT_FILE="${STATE_DIR}/bootcount"
CFG_CONTENTS="${HAGO_ROOT}/contents/WALKMAN/DSP/custom_dsp.ini"
CFG_DATA="${STATE_DIR}/custom_dsp.ini"
MAX_BOOT_FAILS=3
WATCHDOG_DELAY="${CUSTOM_DSP_WATCHDOG_SEC:-10}"

# appmgrservice (hagoromo2) starts HgrmMediaPlayerApp with inherited env.
# Qt 5.3.2 handles local XHR without gates; newer ports can honor these flags.
is_sound_service=0
is_app_manager=0
for arg in "$@"; do
    case "$arg" in
        SoundServiceFw)
            is_sound_service=1
            ;;
        appmgrservice|HgrmMediaPlayerApp)
            is_app_manager=1
            ;;
    esac
done

if [ "$is_sound_service" -ne 1 ]; then
    if [ "$is_app_manager" -eq 1 ]; then
        unset LD_PRELOAD
        export QML_XHR_ALLOW_FILE_READ=1 QML_XHR_ALLOW_FILE_WRITE=1
    fi
    exec "$REAL_BIN" "$@"
fi

# Kill-switch checks
if [ -e "$KILL_CONTENTS" ] || [ -e "$KILL_DATA" ]; then
    exec "$REAL_BIN" "$@"
fi

# Fail-safe if hook library is missing
if [ ! -f "$HOOK_LIB" ]; then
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
    printf 'auto-disabled after %s consecutive failures\n' "$COUNT" > "${KILL_DATA}.tmp.$$" 2>/dev/null && \
        mv "${KILL_DATA}.tmp.$$" "$KILL_DATA" 2>/dev/null
    exec "$REAL_BIN" "$@"
fi

NEXT=$((COUNT + 1))
printf '%s\n' "$NEXT" > "${BOOTCOUNT_FILE}.tmp.$$" 2>/dev/null && \
    mv "${BOOTCOUNT_FILE}.tmp.$$" "$BOOTCOUNT_FILE" 2>/dev/null

# Reset bootcount once SoundServiceFw stays alive past WATCHDOG_DELAY seconds.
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

exec "$REAL_BIN" "$@"
