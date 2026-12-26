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
offload_irqs() {
    for irq in 184 186 187 188 193 202 212 72 163; do
        aff="${SYSOPT_ROOT}/proc/irq/${irq}/smp_affinity"
        if [ -w "$aff" ]; then
            printf '2\n' > "$aff" 2>/dev/null || true
        fi
    done
}

# Tune MT8590 hotplug cpufreq governor for snappier touch/scroll ramp-up without forcing max freq at idle.
tune_cpufreq_ui() {
    hdir="${SYSOPT_ROOT}/sys/devices/system/cpu/cpufreq/hotplug"
    [ -d "$hdir" ] || return 0
    for pair in "up_threshold:40" "cpu_up_threshold:50" "sampling_down_factor:6"; do
        node="${hdir}/${pair%%:*}"
        val="${pair#*:}"
        if [ -w "$node" ]; then
            printf '%s\n' "$val" > "$node" 2>/dev/null || true
        fi
    done
}

# Unlock kernel f_uac2 352.8/384 kHz (and DSD256) clock ranges on A40/A50 (bid2=0/2 -> 1).
# All other kernel readers of icx_pm_helper_bid2 check ==0 (msdc boot), ==3 (musb), ==4 (dsi),
# so 1 behaves identically to stock A40 bid2=2 everywhere except f_uac2 get_max_srate().
unlock_uac2_384k() {
    bid2="${SYSOPT_ROOT}/sys/module/icx_pm_helper/parameters/icx_bid2"
    if [ -w "$bid2" ]; then
        cur=$(cat "$bid2" 2>/dev/null || true)
        case "$cur" in
            0|2) printf '1\n' > "$bid2" 2>/dev/null || true ;;
        esac
    fi
}

# Patch Linux 3.10.26 f_uac2.c in RAM to fix macOS CoreAudio UAC2 sample-rate lockup/stall.
patch_uac2_kernel() {
    kpatch="${SYSOPT_ROOT}/system/vendor/sony/bin/uac2_kpatch"
    if [ -x "$kpatch" ]; then
        "$kpatch" >/dev/null 2>&1 || true
    fi
}

offload_irqs
tune_cpufreq_ui
unlock_uac2_384k
patch_uac2_kernel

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

renice_ui() {
    for pid in $(busybox pidof HgrmMediaPlayerApp 2>/dev/null || true); do
        if [ -d "${SYSOPT_ROOT}/proc/${pid}/task" ]; then
            for tdir in "${SYSOPT_ROOT}/proc/${pid}/task/"*; do
                [ -e "$tdir" ] || continue
                tid="${tdir##*/}"
                comm=$(cat "${tdir}/comm" 2>/dev/null || true)
                case "$comm" in
                    HgrmMediaPlayer|QSGRenderThread)
                        busybox renice -12 "$tid" >/dev/null 2>&1 || true
                        ;;
                esac
            done
        else
            busybox renice -12 "$pid" >/dev/null 2>&1 || true
        fi
    done
}

tune_mmc_queue

# #1: Detached delayed promotion of Audio/BT RT threads + UI/exfatfuse renice + mmcblk1/cpufreq re-tune.
(
    sleep "$DELAY_SEC"
    if [ -e "$KILL_CONTENTS" ] || [ -e "$KILL_DATA" ]; then
        exit 0
    fi
    tune_mmc_queue
    offload_irqs
    tune_cpufreq_ui
    unlock_uac2_384k
    if command -v busybox >/dev/null 2>&1; then
        promote_rt UsbHostConnectionService 52
        promote_rt SoundServiceFw 50
        promote_rt BtTransmitterService 45
        promote_rt BtCommonService 45
        promote_rt mtkbt 45
        promote_rt btif_rxd 55
        renice_ui
        for pid in $(busybox pidof exfatfuse 2>/dev/null || true); do
            busybox renice -5 "$pid" >/dev/null 2>&1 || true
        done
        if [ "$DELAY_SEC" -gt 0 ] 2>/dev/null; then
            sleep "$DELAY_SEC"
            renice_ui
            offload_irqs
        fi
    fi
) </dev/null >/dev/null 2>&1 &

exit 0
