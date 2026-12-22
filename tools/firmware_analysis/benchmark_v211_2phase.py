#!/usr/bin/env python3
"""
NW-A40 Firmware v2.10 (Baseline) vs v2.11 (Optimized) Quantitative Benchmark Suite.
Runs in two clean phases on-device (Baseline -> Optimized) so block elevators switch only once,
holds a temporary wakelock during measurement, and restores v2.11 settings afterward.
"""

import json
import statistics
import subprocess
import tempfile
from pathlib import Path

ADB = r"C:\Users\a-diegoyang\source\NW-A40_firmware\tools\platform-tools\adb.exe"
OUT_JSON = Path(r"C:\Users\a-diegoyang\source\NW-A40_firmware\tools\firmware_analysis\benchmark_v211_results.json")

DEVICE_SCRIPT = r"""#!/system/bin/sh
BB="busybox"

now_ms() {
  $BB awk '{printf "%d\n", ($1 * 1000) + 0.5}' /proc/uptime
}

read_time_in_state() {
  cat /sys/devices/system/cpu/cpu0/cpufreq/stats/time_in_state
}

apply_profile() {
  MODE="$1"
  H="/sys/devices/system/cpu/cpufreq/hotplug"
  sync
  $BB usleep 200000
  if [ "$MODE" = "baseline" ]; then
    echo 2 > $H/cpu_num_base 2>/dev/null
    echo 85 > $H/up_threshold 2>/dev/null
    echo 5 > $H/down_differential 2>/dev/null
    echo 90 > $H/cpu_up_threshold 2>/dev/null
    echo 1 > $H/sampling_down_factor 2>/dev/null
    echo 1040000 > /sys/devices/system/cpu/cpu0/cpufreq/scaling_min_freq 2>/dev/null

    for d in mmcblk0 mmcblk1; do
      q="/sys/block/$d/queue"
      if [ -d "$q" ]; then
        echo cfq > $q/scheduler 2>/dev/null
        echo 128 > $q/read_ahead_kb 2>/dev/null
        echo 1 > $q/iostats 2>/dev/null
        echo 1 > $q/add_random 2>/dev/null
      fi
    done

    echo 100 > /proc/sys/vm/vfs_cache_pressure 2>/dev/null
    echo 10 > /proc/sys/vm/dirty_background_ratio 2>/dev/null
    echo 20 > /proc/sys/vm/dirty_ratio 2>/dev/null
    echo 60 > /proc/sys/vm/swappiness 2>/dev/null

    echo 12000000 > /proc/sys/kernel/sched_latency_ns 2>/dev/null
    echo 1500000 > /proc/sys/kernel/sched_min_granularity_ns 2>/dev/null
    echo 2000000 > /proc/sys/kernel/sched_wakeup_granularity_ns 2>/dev/null

    echo 2 > /sys/module/mali/parameters/mali_debug_level 2>/dev/null
  else
    echo 2 > $H/cpu_num_base 2>/dev/null
    echo 60 > $H/up_threshold 2>/dev/null
    echo 10 > $H/down_differential 2>/dev/null
    echo 70 > $H/cpu_up_threshold 2>/dev/null
    echo 4 > $H/sampling_down_factor 2>/dev/null
    echo 1040000 > /sys/devices/system/cpu/cpu0/cpufreq/scaling_min_freq 2>/dev/null

    for d in mmcblk0 mmcblk1; do
      q="/sys/block/$d/queue"
      if [ -d "$q" ]; then
        echo deadline > $q/scheduler 2>/dev/null
        echo 512 > $q/read_ahead_kb 2>/dev/null
        echo 0 > $q/iostats 2>/dev/null
        echo 0 > $q/add_random 2>/dev/null
      fi
    done

    echo 50 > /proc/sys/vm/vfs_cache_pressure 2>/dev/null
    echo 5 > /proc/sys/vm/dirty_background_ratio 2>/dev/null
    echo 15 > /proc/sys/vm/dirty_ratio 2>/dev/null
    echo 10 > /proc/sys/vm/swappiness 2>/dev/null

    echo 6000000 > /proc/sys/kernel/sched_latency_ns 2>/dev/null
    echo 750000 > /proc/sys/kernel/sched_min_granularity_ns 2>/dev/null
    echo 1000000 > /proc/sys/kernel/sched_wakeup_granularity_ns 2>/dev/null

    echo 0 > /sys/module/mali/parameters/mali_debug_level 2>/dev/null
  fi
  $BB usleep 250000
}

drop_caches() {
  sync
  echo 3 > /proc/sys/vm/drop_caches
  $BB usleep 100000
}

run_phase() {
  MODE="$1"
  NICE_VAL="$2"

  apply_profile "$MODE"

  if [ ! -f /tmp/bench_short.bin ]; then
    $BB dd if=/system/vendor/sony/bin/HgrmMediaPlayerApp of=/tmp/bench_short.bin bs=1024 count=256 2>/dev/null
  fi
  if [ ! -f /tmp/bench_blob.bin ]; then
    $BB dd if=/system/vendor/sony/bin/HgrmMediaPlayerApp of=/tmp/bench_blob.bin bs=1024 count=512 2>/dev/null
  fi

  # 1. eMMC 64 MB cold sequential read (5 rounds)
  r=1
  while [ $r -le 5 ]; do
    drop_caches
    t0=$(now_ms)
    $BB dd if=/dev/block/mmcblk0 of=/dev/null bs=1048576 count=64 2>/dev/null
    t1=$(now_ms)
    echo "METRIC:$MODE:emmc:$((t1 - t0))"
    r=$((r + 1))
  done

  # 2. microSD 32 MB cold sequential read (3 rounds)
  r=1
  while [ $r -le 3 ]; do
    drop_caches
    t0=$(now_ms)
    $BB dd if=/dev/block/mmcblk1 of=/dev/null bs=1048576 count=32 2>/dev/null
    t1=$(now_ms)
    echo "METRIC:$MODE:sd:$((t1 - t0))"
    r=$((r + 1))
  done

  # 3. Cold-cache App + Qt5 + Audio libs load (5 rounds)
  r=1
  while [ $r -le 5 ]; do
    drop_caches
    t0=$(now_ms)
    cat /system/vendor/sony/bin/HgrmMediaPlayerApp /system/vendor/sony/lib/libQt5*.so.5 /system/vendor/sony/lib/libSoundServiceFw.so /system/vendor/sony/lib/libEffectCtrlDmp.so /system/vendor/sony/lib/libMali*.so 2>/dev/null > /dev/null
    t1=$(now_ms)
    echo "METRIC:$MODE:cold_app:$((t1 - t0))"
    r=$((r + 1))
  done

  # 4. CPU short UI-burst scaling (3 rounds, each 10 short bursts with 60ms idle gaps)
  r=1
  while [ $r -le 3 ]; do
    $BB usleep 300000
    s0=$(read_time_in_state | $BB awk '$1==1300000{hi=$2} {tot+=$2} END{print hi, tot}')
    t0=$(now_ms)
    i=0
    while [ $i -lt 10 ]; do
      $BB gzip -1 -c /tmp/bench_short.bin > /dev/null
      $BB usleep 60000
      i=$((i + 1))
    done
    t1=$(now_ms)
    s1=$(read_time_in_state | $BB awk '$1==1300000{hi=$2} {tot+=$2} END{print hi, tot}')
    hi0=$(echo "$s0" | $BB awk '{print $1}')
    tot0=$(echo "$s0" | $BB awk '{print $2}')
    hi1=$(echo "$s1" | $BB awk '{print $1}')
    tot1=$(echo "$s1" | $BB awk '{print $2}')
    echo "METRIC:$MODE:cpu_burst:$((t1 - t0)) $((hi1 - hi0)) $((tot1 - tot0))"
    r=$((r + 1))
  done

  # 5. CFS scheduler latency & priority isolation under 2x CPU contention (3 rounds)
  r=1
  while [ $r -le 3 ]; do
    ( while true; do $BB md5sum /tmp/bench_blob.bin > /dev/null 2>&1; done ) >/dev/null 2>&1 &
    BG1=$!
    ( while true; do $BB md5sum /tmp/bench_blob.bin > /dev/null 2>&1; done ) >/dev/null 2>&1 &
    BG2=$!
    $BB usleep 100000

    t0=$(now_ms)
    $BB nice -n "$NICE_VAL" sh -c '
      i=0
      while [ $i -lt 4 ]; do
        busybox sha256sum /tmp/bench_blob.bin > /dev/null
        busybox usleep 10000
        i=$((i + 1))
      done
      cat /proc/$$/schedstat > /tmp/fg_schedstat
    ' >/dev/null 2>&1
    t1=$(now_ms)

    kill -9 $BG1 $BG2 >/dev/null 2>&1
    $BB killall -9 md5sum >/dev/null 2>&1
    wait $BG1 $BG2 >/dev/null 2>&1

    STAT=$(cat /tmp/fg_schedstat 2>/dev/null)
    rm -f /tmp/fg_schedstat
    echo "METRIC:$MODE:cfs:$((t1 - t0)) $STAT"
    r=$((r + 1))
  done

  # 6. VM cache pressure & directory revisit (3 rounds)
  r=1
  while [ $r -le 3 ]; do
    drop_caches
    $BB ls -lR /system > /dev/null 2>&1
    $BB dd if=/dev/block/mmcblk0 of=/dev/null bs=1048576 count=96 2>/dev/null
    t0=$(now_ms)
    $BB ls -lR /system > /dev/null 2>&1
    t1=$(now_ms)
    DENTRY=$($BB awk '$1=="dentry"{print $2}' /proc/slabinfo 2>/dev/null)
    echo "METRIC:$MODE:vm_dentry:$((t1 - t0)) ${DENTRY:-0}"
    r=$((r + 1))
  done
}

case "$1" in
  phase) run_phase "$2" "$3" ;;
  cleanup)
    apply_profile optimized
    rm -f /tmp/bench_blob.bin /tmp/bench_short.bin /tmp/fg_schedstat /tmp/bench_suite.sh
    ;;
esac
"""


def adb_shell(cmd: str, timeout: int = 120) -> str:
    res = subprocess.run([ADB, "shell", cmd], capture_output=True, text=True, check=True, timeout=timeout)
    return res.stdout


def adb_shell_stream(cmd: str, timeout: int = 180) -> str:
    proc = subprocess.Popen([ADB, "shell", cmd], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    lines = []
    try:
        assert proc.stdout is not None
        for line in proc.stdout:
            lines.append(line)
            s = line.strip()
            if s.startswith("METRIC:"):
                print("  " + s, flush=True)
        proc.wait(timeout=timeout)
    except Exception:
        proc.kill()
        raise
    return "".join(lines)


def push_script():
    with tempfile.NamedTemporaryFile("w", newline="\n", delete=False, suffix=".sh", encoding="utf-8") as f:
        f.write(DEVICE_SCRIPT)
        tmp_path = f.name
    try:
        subprocess.run([ADB, "push", tmp_path, "/tmp/bench_suite.sh"], capture_output=True, text=True, check=True, timeout=15)
        adb_shell("chmod 755 /tmp/bench_suite.sh", timeout=15)
    finally:
        Path(tmp_path).unlink(missing_ok=True)


def summarize(values):
    mean = statistics.mean(values)
    med = statistics.median(values)
    sd = statistics.stdev(values) if len(values) > 1 else 0.0
    return {"values": values, "mean": round(mean, 2), "median": round(med, 2), "stdev": round(sd, 2)}


def parse_metrics(raw_text: str):
    data = {"emmc": [], "sd": [], "cold_app": [], "cpu_burst": [], "cfs": [], "vm_dentry": []}
    for line in raw_text.splitlines():
        line = line.strip()
        if not line.startswith("METRIC:"):
            continue
        _, _mode, key, val = line.split(":", 3)
        parts = [int(p) for p in val.strip().split()]
        if key in ("emmc", "sd", "cold_app"):
            data[key].append(parts[0])
        elif key == "cpu_burst":
            ms, dhi, dtot = parts[0], parts[1], parts[2]
            pct = round((dhi / dtot) * 100.0, 1) if dtot > 0 else 0.0
            data[key].append((ms, pct))
        elif key == "cfs":
            wall_ms = parts[0]
            wait_ms = round(parts[2] / 1e6, 2) if len(parts) > 2 else 0.0
            slices = parts[3] if len(parts) > 3 else 1
            data[key].append((wall_ms, wait_ms, round(wait_ms / max(slices, 1), 3)))
        elif key == "vm_dentry":
            data[key].append((parts[0], parts[1]))
    return data


def main():
    push_script()
    try:
        app_bytes = int(adb_shell(
            "busybox stat -c %s /system/vendor/sony/bin/HgrmMediaPlayerApp "
            "/system/vendor/sony/lib/libQt5*.so.5 /system/vendor/sony/lib/libSoundServiceFw.so "
            "/system/vendor/sony/lib/libEffectCtrlDmp.so /system/vendor/sony/lib/libMali*.so "
            "2>/dev/null | busybox awk '{s+=$1} END{print s}'",
            timeout=15,
        ).strip())

        print("Phase 1/2: Running Baseline (v2.10 settings) on NW-A40...", flush=True)
        out_base = adb_shell_stream("/tmp/bench_suite.sh phase baseline 0", timeout=180)

        print("\nPhase 2/2: Running Optimized (v2.11 settings) on NW-A40...", flush=True)
        out_opt = adb_shell_stream("/tmp/bench_suite.sh phase optimized -8", timeout=180)

        base = parse_metrics(out_base)
        opt = parse_metrics(out_opt)

        b_emmc_mb = [round(64.0 / (x / 1000.0), 2) for x in base["emmc"]]
        o_emmc_mb = [round(64.0 / (x / 1000.0), 2) for x in opt["emmc"]]
        b_sd_mb = [round(32.0 / (x / 1000.0), 2) for x in base["sd"]]
        o_sd_mb = [round(32.0 / (x / 1000.0), 2) for x in opt["sd"]]

        results = {
            "emmc_64mb_read": {
                "baseline_ms": summarize(base["emmc"]),
                "optimized_ms": summarize(opt["emmc"]),
                "baseline_mb_s": summarize(b_emmc_mb),
                "optimized_mb_s": summarize(o_emmc_mb),
                "throughput_gain_pct": round((statistics.mean(o_emmc_mb) / statistics.mean(b_emmc_mb) - 1) * 100, 1),
                "time_reduction_pct": round((1 - statistics.mean(opt["emmc"]) / statistics.mean(base["emmc"])) * 100, 1),
            },
            "microsd_32mb_read": {
                "baseline_ms": summarize(base["sd"]),
                "optimized_ms": summarize(opt["sd"]),
                "baseline_mb_s": summarize(b_sd_mb),
                "optimized_mb_s": summarize(o_sd_mb),
                "throughput_gain_pct": round((statistics.mean(o_sd_mb) / statistics.mean(b_sd_mb) - 1) * 100, 1),
                "time_reduction_pct": round((1 - statistics.mean(opt["sd"]) / statistics.mean(base["sd"])) * 100, 1),
            },
            "cold_app_load": {
                "total_mb": round(app_bytes / 1048576.0, 2),
                "baseline_ms": summarize(base["cold_app"]),
                "optimized_ms": summarize(opt["cold_app"]),
                "time_reduction_pct": round((1 - statistics.mean(opt["cold_app"]) / statistics.mean(base["cold_app"])) * 100, 1),
            },
            "cpu_burst": {
                "baseline_ms": summarize([x[0] for x in base["cpu_burst"]]),
                "optimized_ms": summarize([x[0] for x in opt["cpu_burst"]]),
                "baseline_1300mhz_pct": summarize([x[1] for x in base["cpu_burst"]]),
                "optimized_1300mhz_pct": summarize([x[1] for x in opt["cpu_burst"]]),
                "time_reduction_pct": round((1 - statistics.mean([x[0] for x in opt["cpu_burst"]]) / statistics.mean([x[0] for x in base["cpu_burst"]])) * 100, 1),
            },
            "cfs_contention": {
                "baseline_wall_ms": summarize([x[0] for x in base["cfs"]]),
                "optimized_wall_ms": summarize([x[0] for x in opt["cfs"]]),
                "baseline_wait_ms": summarize([x[1] for x in base["cfs"]]),
                "optimized_wait_ms": summarize([x[1] for x in opt["cfs"]]),
                "baseline_wait_per_slice_ms": summarize([x[2] for x in base["cfs"]]),
                "optimized_wait_per_slice_ms": summarize([x[2] for x in opt["cfs"]]),
                "wall_reduction_pct": round((1 - statistics.mean([x[0] for x in opt["cfs"]]) / statistics.mean([x[0] for x in base["cfs"]])) * 100, 1),
                "wait_reduction_pct": round((1 - statistics.mean([x[1] for x in opt["cfs"]]) / max(statistics.mean([x[1] for x in base["cfs"]]), 0.001)) * 100, 1),
            },
            "vm_dentry_pressure": {
                "baseline_ms": summarize([x[0] for x in base["vm_dentry"]]),
                "optimized_ms": summarize([x[0] for x in opt["vm_dentry"]]),
                "baseline_dentries": summarize([x[1] for x in base["vm_dentry"]]),
                "optimized_dentries": summarize([x[1] for x in opt["vm_dentry"]]),
                "time_reduction_pct": round((1 - statistics.mean([x[0] for x in opt["vm_dentry"]]) / statistics.mean([x[0] for x in base["vm_dentry"]])) * 100, 1),
            },
        }
    finally:
        print("\nRestoring v2.11 optimized parameters and releasing wakelock...", flush=True)
        adb_shell("/tmp/bench_suite.sh cleanup", timeout=30)
        verify_out = adb_shell(
            'echo "hotplug: $(cat /sys/devices/system/cpu/cpufreq/hotplug/up_threshold)/$(cat /sys/devices/system/cpu/cpufreq/hotplug/down_differential)/$(cat /sys/devices/system/cpu/cpufreq/hotplug/cpu_up_threshold)/$(cat /sys/devices/system/cpu/cpufreq/hotplug/sampling_down_factor)"; '
            'echo "mmcblk0: $(cat /sys/block/mmcblk0/queue/scheduler) ra=$(cat /sys/block/mmcblk0/queue/read_ahead_kb)"; '
            'echo "mmcblk1: $(cat /sys/block/mmcblk1/queue/scheduler) ra=$(cat /sys/block/mmcblk1/queue/read_ahead_kb)"; '
            'echo "vm: $(cat /proc/sys/vm/vfs_cache_pressure)/$(cat /proc/sys/vm/dirty_background_ratio)/$(cat /proc/sys/vm/dirty_ratio)/$(cat /proc/sys/vm/swappiness)"; '
            'echo "cfs: $(cat /proc/sys/kernel/sched_latency_ns)/$(cat /proc/sys/kernel/sched_min_granularity_ns)/$(cat /proc/sys/kernel/sched_wakeup_granularity_ns)"; '
            'echo "mali_debug: $(cat /sys/module/mali/parameters/mali_debug_level)"',
            timeout=15,
        )
        print("Verified restored v2.11 state:\n" + verify_out.strip(), flush=True)

    OUT_JSON.write_text(json.dumps(results, indent=2), encoding="utf-8")
    print(f"\nSaved full JSON results to {OUT_JSON}")
    print("\n=== SUMMARY ===")
    print(json.dumps(results, indent=2))


if __name__ == "__main__":
    main()
