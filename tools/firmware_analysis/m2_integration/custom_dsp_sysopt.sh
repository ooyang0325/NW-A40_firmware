#!/system/bin/sh
# Batch 2 system & RT scheduling optimizer for Sony NW-A40 (MrWalkman A50-port)
# Invoked once per boot by hagodaemon_dsp_wrapper.sh when starting SoundServiceFw.

SYSOPT_ROOT="${CUSTOM_DSP_ROOT:-}"
KILL_CONTENTS="${SYSOPT_ROOT}/contents/custom_dsp_off"
KILL_DATA="${SYSOPT_ROOT}/data/custom_dsp/disabled"
LOCK_DIR="${SYSOPT_ROOT}/tmp/.custom_dsp_sysopt_done"
DELAY_SEC="${CUSTOM_DSP_SYSOPT_DELAY:-8}"

if [ -e "$KILL_CONTENTS" ] || [ -e "$KILL_DATA" ]; then
    exit 0
fi

[ -d "${SYSOPT_ROOT}/tmp" ] || mkdir -p "${SYSOPT_ROOT}/tmp" 2>/dev/null
mkdir "$LOCK_DIR" 2>/dev/null || exit 0

# #2: Offload display/GPU/MMC/touch IRQs to CPU1, leaving audio I2S/I2C & BTIF DMA (103,104) on CPU0.
for irq in 184 186 187 188 193 202 212 72 163; do
    aff="${SYSOPT_ROOT}/proc/irq/${irq}/smp_affinity"
    if [ -w "$aff" ]; then
        printf '2\n' > "$aff" 2>/dev/null || true
    fi
done

# #11: Reduce kernel printk console noise.
printk_file="${SYSOPT_ROOT}/proc/sys/kernel/printk"
if [ -w "$printk_file" ]; then
    printf '3 4 1 3\n' > "$printk_file" 2>/dev/null || true
fi

# #12: Tune microSD (mmcblk1) I/O queue.
tune_mmc_queue() {
    qdir="${SYSOPT_ROOT}/sys/block/mmcblk1/queue"
    [ -d "$qdir" ] || return 0
    for pair in "scheduler:deadline" "read_ahead_kb:512" "add_random:0" "iostats:0"; do
        node="${qdir}/${pair%%:*}"
        val="${pair#*:}"
        if [ -w "$node" ]; then
            printf '%s\n' "$val" > "$node" 2>/dev/null || true
        fi
    done
}

promote_rt() {
    proc_name="$1"
    prio="$2"
    pids=$(busybox pidof "$proc_name" 2>/dev/null || true)
    [ -n "$pids" ] || return 0
    for pid in $pids; do
        tids=""
        if [ -d "${SYSOPT_ROOT}/proc/${pid}/task" ]; then
            for tdir in "${SYSOPT_ROOT}/proc/${pid}/task/"*; do
                [ -e "$tdir" ] || continue
                tids="${tids} ${tdir##*/}"
            done
        fi
        if [ -z "$tids" ]; then
            tids="$pid"
        fi
        for tid in $tids; do
            busybox chrt -f -p "$prio" "$tid" >/dev/null 2>&1 || true
        done
    done
}

tune_mmc_queue

# #1: Detached delayed promotion of Audio/BT RT threads + exfatfuse renice + mmcblk1 re-tune.
(
    sleep "$DELAY_SEC"
    if [ -e "$KILL_CONTENTS" ] || [ -e "$KILL_DATA" ]; then
        exit 0
    fi
    tune_mmc_queue
    if command -v busybox >/dev/null 2>&1; then
        promote_rt SoundServiceFw 50
        promote_rt BtTransmitterService 45
        promote_rt BtCommonService 45
        promote_rt mtkbt 45
        promote_rt btif_rxd 55
        for pid in $(busybox pidof exfatfuse 2>/dev/null || true); do
            busybox renice -5 "$pid" >/dev/null 2>&1 || busybox renice -n -5 "$pid" >/dev/null 2>&1 || true
        done
    fi
) </dev/null >/dev/null 2>&1 &

exit 0
