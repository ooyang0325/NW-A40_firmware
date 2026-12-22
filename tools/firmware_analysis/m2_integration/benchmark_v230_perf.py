#!/usr/bin/env python3
"""Live NW-A40 A/B performance benchmark for v2.30 Batch 2 system optimizations."""

from __future__ import annotations

import argparse
import json
import re
import shutil
import sys
from datetime import datetime, timezone
from pathlib import Path
from typing import Any, Dict, List, Optional, Sequence, Tuple

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

from deploy_m2_adb import AdbClient, AdbError, DEFAULT_ADB  # noqa: E402

TARGET_PROCS = (
    "SoundServiceFw",
    "BtTransmitterService",
    "mtkbt",
    "btif_rxd",
    "exfatfuse",
    "HgrmMediaPlayerApp",
)
OFFLOADED_IRQS = ("184", "186", "187", "188", "193", "202", "212", "72", "163")
AUDIO_BT_IRQS = ("103", "104")
POLICY_NAMES = {0: "SCHED_OTHER", 1: "SCHED_FIFO", 2: "SCHED_RR", 3: "SCHED_BATCH", 5: "SCHED_IDLE"}


def parse_proc_stat(stat_line: str) -> Optional[Dict[str, Any]]:
    rparen = stat_line.rfind(")")
    if rparen == -1:
        return None
    rest = stat_line[rparen + 2:].split()
    if len(rest) <= 38:
        return None
    nice = int(rest[16])
    rtprio = int(rest[37])
    policy_num = int(rest[38])
    return {
        "policy": POLICY_NAMES.get(policy_num, str(policy_num)),
        "rtprio": rtprio,
        "nice": nice,
    }


def parse_proc_status(status_text: str) -> Dict[str, Optional[int]]:
    vm_rss_kb: Optional[int] = None
    nonvol_ctxt = 0
    found_ctxt = False
    for line in status_text.splitlines():
        if line.startswith("VmRSS:"):
            m = re.search(r"(\d+)", line)
            if m:
                vm_rss_kb = int(m.group(1))
        elif line.startswith("nonvoluntary_ctxt_switches:"):
            m = re.search(r"(\d+)", line)
            if m:
                nonvol_ctxt += int(m.group(1))
                found_ctxt = True
    return {
        "vm_rss_kb": vm_rss_kb,
        "nonvoluntary_ctxt_switches": nonvol_ctxt if found_ctxt else None,
    }


def parse_interrupts(text: str) -> Dict[str, Any]:
    irqs: Dict[str, Dict[str, Any]] = {}
    offloaded_cpu0 = offloaded_cpu1 = 0
    audiobt_cpu0 = audiobt_cpu1 = 0

    for line in text.splitlines():
        m = re.match(r"^\s*(\d+):\s+(\d+)\s+(\d+)\s+(.*)$", line)
        if not m:
            continue
        irq_id, c0_s, c1_s, desc = m.groups()
        c0, c1 = int(c0_s), int(c1_s)
        irqs[irq_id] = {"cpu0": c0, "cpu1": c1, "desc": desc.strip()}
        if irq_id in OFFLOADED_IRQS:
            offloaded_cpu0 += c0
            offloaded_cpu1 += c1
        elif irq_id in AUDIO_BT_IRQS or re.search(r"\b(btif|i2c|i2s|audio|afe)\b", desc, re.I):
            audiobt_cpu0 += c0
            audiobt_cpu1 += c1

    return {
        "offloaded": {"cpu0": offloaded_cpu0, "cpu1": offloaded_cpu1},
        "audio_bt": {"cpu0": audiobt_cpu0, "cpu1": audiobt_cpu1},
        "irqs": irqs,
    }


def parse_dd_throughput(dd_output: str) -> Optional[float]:
    # BusyBox dd: "33554432 bytes (32.0MB) copied, 1.234567 seconds, 25.9MB/s"
    m_rate = re.search(r"([0-9]+(?:\.[0-9]+)?)\s*([KMG]?B)/s", dd_output, re.I)
    if m_rate:
        val = float(m_rate.group(1))
        unit = m_rate.group(2).upper()
        if unit == "KB":
            return round(val / 1024.0, 2)
        if unit == "MB":
            return round(val, 2)
        if unit == "GB":
            return round(val * 1024.0, 2)
        return round(val / (1024.0 * 1024.0), 2)
    m_bytes = re.search(r"(\d+)\s+bytes.*?([0-9]+(?:\.[0-9]+)?)\s+seconds", dd_output, re.S)
    if m_bytes:
        secs = float(m_bytes.group(2))
        if secs > 0:
            return round(int(m_bytes.group(1)) / (1024.0 * 1024.0) / secs, 2)
    return None


def _collect_process_metrics(adb: AdbClient, proc_name: str) -> Dict[str, Any]:
    comm_prefix = proc_name[:15]
    pid_out = adb.shell(
        f"pids=$(busybox pidof '{proc_name}' 2>/dev/null); "
        f"if [ -z \"$pids\" ]; then "
        f"for p in /proc/[0-9]*; do "
        f"c=$(cat \"$p/comm\" 2>/dev/null); "
        f"if [ \"$c\" = '{proc_name}' ] || [ \"$c\" = '{comm_prefix}' ]; then pids=\"$pids ${{p#/proc/}}\"; fi; "
        f"done; fi; echo $pids",
        check=False,
    )
    pids = [tok for tok in pid_out.split() if tok.isdigit()]
    if not pids:
        return {"running": False, "pids": []}

    pid = pids[0]
    raw = adb.shell(
        f"echo '===STATUS==='; cat '/proc/{pid}/status' 2>/dev/null; "
        f"echo '===TASKS==='; "
        f"for t in /proc/{pid}/task/*; do "
        f"[ -r \"$t/stat\" ] && echo \"STAT=$(cat \"$t/stat\" 2>/dev/null)\"; "
        f"[ -r \"$t/status\" ] && grep '^nonvoluntary_ctxt_switches:' \"$t/status\" 2>/dev/null; "
        f"done",
        check=False,
    )
    status_lines: List[str] = []
    threads: List[Dict[str, Any]] = []
    total_nonvol = 0
    saw_nonvol = False
    section = ""
    for line in raw.splitlines():
        if line == "===STATUS===":
            section = "status"
            continue
        if line == "===TASKS===":
            section = "tasks"
            continue
        if section == "status":
            status_lines.append(line)
        elif section == "tasks":
            if line.startswith("STAT="):
                parsed = parse_proc_stat(line[5:])
                if parsed:
                    threads.append(parsed)
            elif line.startswith("nonvoluntary_ctxt_switches:"):
                m = re.search(r"(\d+)", line)
                if m:
                    total_nonvol += int(m.group(1))
                    saw_nonvol = True

    proc_status = parse_proc_status("\n".join(status_lines))
    # Summarize highest RT priority / non-OTHER policy across threads if any thread was promoted.
    best_thread = max(
        threads,
        key=lambda t: (1 if t["policy"] != "SCHED_OTHER" else 0, t["rtprio"], -t["nice"]),
        default={"policy": "unknown", "rtprio": 0, "nice": 0},
    )
    return {
        "running": True,
        "pids": pids,
        "thread_count": len(threads),
        "policy": best_thread["policy"],
        "rtprio": best_thread["rtprio"],
        "nice": best_thread["nice"],
        "vm_rss_kb": proc_status["vm_rss_kb"],
        "nonvoluntary_ctxt_switches": total_nonvol if saw_nonvol else proc_status["nonvoluntary_ctxt_switches"],
    }


def collect_benchmark(adb: AdbClient, label: str) -> Dict[str, Any]:
    procs = {name: _collect_process_metrics(adb, name) for name in TARGET_PROCS}

    irq_raw = adb.shell("cat /proc/interrupts 2>/dev/null", check=False)
    interrupts = parse_interrupts(irq_raw)

    sys_raw = adb.shell(
        "echo \"printk=$(cat /proc/sys/kernel/printk 2>/dev/null | tr '\\n' ' ')\"; "
        "for k in scheduler read_ahead_kb add_random iostats; do "
        "echo \"mmc_$k=$(cat /sys/block/mmcblk1/queue/$k 2>/dev/null || echo missing)\"; "
        "done; "
        "echo \"exfat_conf=$(cat /etc/exfatfuse.conf 2>/dev/null | tr '\\n' ' ' || echo missing)\"; "
        "echo \"sd_mounted=$(grep -q ' /contents_ext ' /proc/mounts 2>/dev/null && echo yes || echo no)\"",
        check=False,
    )
    sys_info: Dict[str, str] = {}
    for line in sys_raw.splitlines():
        if "=" in line:
            k, v = line.split("=", 1)
            sys_info[k.strip()] = v.strip()

    exfat_conf = sys_info.get("exfat_conf", "missing")
    exfat_single_thread = bool(re.search(r"(?:^|\s)-s(?:\s|$)", exfat_conf)) if exfat_conf != "missing" else None

    # 32 MB sequential read throughput (drop caches best-effort before each read)
    emmc_dd = adb.shell(
        "echo 3 > /proc/sys/vm/drop_caches 2>/dev/null || true; "
        "busybox dd if=/dev/block/mmcblk0 of=/dev/null bs=1048576 count=32 2>&1",
        check=False,
    )
    emmc_mb_s = parse_dd_throughput(emmc_dd)

    sd_mb_s: Optional[float] = None
    sd_source = "unmounted"
    if sys_info.get("sd_mounted") == "yes":
        sd_file = adb.shell(
            "find /contents_ext -type f -size +33554431c 2>/dev/null | head -n 1",
            check=False,
        ).strip()
        if sd_file:
            sd_source = sd_file
            sd_dd = adb.shell(
                f"echo 3 > /proc/sys/vm/drop_caches 2>/dev/null || true; "
                f"busybox dd if='{sd_file}' of=/dev/null bs=1048576 count=32 2>&1",
                check=False,
            )
            sd_mb_s = parse_dd_throughput(sd_dd)
        else:
            sd_source = "/dev/block/mmcblk1"
            sd_dd = adb.shell(
                "echo 3 > /proc/sys/vm/drop_caches 2>/dev/null || true; "
                "busybox dd if=/dev/block/mmcblk1 of=/dev/null bs=1048576 count=32 2>&1",
                check=False,
            )
            sd_mb_s = parse_dd_throughput(sd_dd)

    return {
        "label": label,
        "timestamp_utc": datetime.now(timezone.utc).isoformat(),
        "processes": procs,
        "interrupts": {
            "offloaded": interrupts["offloaded"],
            "audio_bt": interrupts["audio_bt"],
        },
        "sysfs": {
            "printk": sys_info.get("printk", "missing"),
            "mmcblk1_scheduler": sys_info.get("mmc_scheduler", "missing"),
            "mmcblk1_read_ahead_kb": sys_info.get("mmc_read_ahead_kb", "missing"),
            "mmcblk1_add_random": sys_info.get("mmc_add_random", "missing"),
            "mmcblk1_iostats": sys_info.get("mmc_iostats", "missing"),
            "exfatfuse_conf": exfat_conf,
            "exfatfuse_single_thread_flag": exfat_single_thread,
        },
        "throughput_mb_s": {
            "emmc_32m": emmc_mb_s,
            "microsd_32m": sd_mb_s,
            "microsd_source": sd_source,
        },
    }


def _fmt_delta(base: Optional[float], opt: Optional[float], unit: str = "", higher_better: bool = True) -> str:
    if base is None or opt is None:
        return "n/a"
    diff = opt - base
    if base == 0:
        return f"{diff:+.2f}{unit}" if isinstance(diff, float) else f"{diff:+d}{unit}"
    pct = (diff / base) * 100.0
    sign = "+" if diff > 0 else ""
    if isinstance(base, int) and isinstance(opt, int):
        return f"{diff:+d}{unit} ({pct:+.1f}%)"
    return f"{sign}{diff:.2f}{unit} ({pct:+.1f}%)"


def format_comparison_markdown(base: Dict[str, Any], opt: Dict[str, Any]) -> str:
    b_lbl = base.get("label", "baseline")
    o_lbl = opt.get("label", "optimized")
    lines = [
        f"## NW-A40 Performance A/B Comparison ({b_lbl} vs {o_lbl})",
        "",
        "### 1. Thread Scheduling & Context Switches",
        f"| Process | {b_lbl} (policy/rt/nice) | {o_lbl} (policy/rt/nice) | Nonvol CtxtSw Delta | VmRSS (kB) |",
        "|---|---|---|---|---|",
    ]
    for name in TARGET_PROCS:
        bp = base.get("processes", {}).get(name, {})
        op = opt.get("processes", {}).get(name, {})
        b_sched = f"{bp.get('policy', '-')}/{bp.get('rtprio', '-')}/{bp.get('nice', '-')}" if bp.get("running") else "not running"
        o_sched = f"{op.get('policy', '-')}/{op.get('rtprio', '-')}/{op.get('nice', '-')}" if op.get("running") else "not running"
        ctxt_delta = _fmt_delta(bp.get("nonvoluntary_ctxt_switches"), op.get("nonvoluntary_ctxt_switches"))
        rss = f"{bp.get('vm_rss_kb', '-')} -> {op.get('vm_rss_kb', '-')}"
        lines.append(f"| `{name}` | {b_sched} | {o_sched} | {ctxt_delta} | {rss} |")

    bi = base.get("interrupts", {})
    oi = opt.get("interrupts", {})
    lines.extend([
        "",
        "### 2. IRQ CPU0 vs CPU1 Distribution",
        f"| IRQ Group | {b_lbl} (CPU0 / CPU1) | {o_lbl} (CPU0 / CPU1) |",
        "|---|---|---|",
        f"| Display/GPU/MMC (`184..163`) | {bi.get('offloaded', {}).get('cpu0', '-')} / {bi.get('offloaded', {}).get('cpu1', '-')} | {oi.get('offloaded', {}).get('cpu0', '-')} / {oi.get('offloaded', {}).get('cpu1', '-')} |",
        f"| Audio/BTIF/I2C (`103,104`) | {bi.get('audio_bt', {}).get('cpu0', '-')} / {bi.get('audio_bt', {}).get('cpu1', '-')} | {oi.get('audio_bt', {}).get('cpu0', '-')} / {oi.get('audio_bt', {}).get('cpu1', '-')} |",
        "",
        "### 3. Kernel, Storage Queue & Throughput",
        f"| Metric | {b_lbl} | {o_lbl} | Delta |",
        "|---|---|---|---|",
    ])
    bs, os_ = base.get("sysfs", {}), opt.get("sysfs", {})
    for key, label in (
        ("printk", "`/proc/sys/kernel/printk`"),
        ("mmcblk1_scheduler", "`mmcblk1` scheduler"),
        ("mmcblk1_read_ahead_kb", "`mmcblk1` read_ahead_kb"),
        ("mmcblk1_add_random", "`mmcblk1` add_random"),
        ("mmcblk1_iostats", "`mmcblk1` iostats"),
        ("exfatfuse_single_thread_flag", "`exfatfuse.conf` `-s`"),
    ):
        lines.append(f"| {label} | `{bs.get(key, '-')}` | `{os_.get(key, '-')}` | - |")

    bt, ot = base.get("throughput_mb_s", {}), opt.get("throughput_mb_s", {})
    lines.append(
        f"| eMMC 32 MB seq read | {bt.get('emmc_32m', '-')} MB/s | {ot.get('emmc_32m', '-')} MB/s | "
        f"{_fmt_delta(bt.get('emmc_32m'), ot.get('emmc_32m'), ' MB/s')} |"
    )
    lines.append(
        f"| microSD 32 MB seq read | {bt.get('microsd_32m', '-')} MB/s | {ot.get('microsd_32m', '-')} MB/s | "
        f"{_fmt_delta(bt.get('microsd_32m'), ot.get('microsd_32m'), ' MB/s')} |"
    )
    return "\n".join(lines)


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Measure live NW-A40 Batch 2 performance metrics via ADB or compare two JSON snapshots."
    )
    parser.add_argument("--adb", type=Path, help="Path to adb executable")
    parser.add_argument("-s", "--serial", default=None, help="Target ADB device serial")
    parser.add_argument("--label", default="snapshot", help="Label for this measurement (e.g. baseline, optimized)")
    parser.add_argument("--out", type=Path, help="Write JSON results to this file")
    parser.add_argument("--compare", nargs=2, metavar=("BASE_JSON", "OPT_JSON"), type=Path,
                        help="Compare two saved JSON results and print a Markdown delta table")
    return parser


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    if args.compare:
        base = json.loads(args.compare[0].read_text(encoding="utf-8"))
        opt = json.loads(args.compare[1].read_text(encoding="utf-8"))
        print(format_comparison_markdown(base, opt))
        return 0

    default_adb = DEFAULT_ADB if DEFAULT_ADB.is_file() else Path(shutil.which("adb") or "adb")
    adb = AdbClient(adb_path=args.adb or default_adb, serial=args.serial)
    try:
        results = collect_benchmark(adb, args.label)
    except (AdbError, OSError) as exc:
        print(f"Error: {exc}", file=sys.stderr)
        return 1

    payload = json.dumps(results, indent=2)
    if args.out:
        args.out.write_text(payload + "\n", encoding="utf-8")
        print(f"Saved benchmark results ({args.label}) to {args.out}")
    else:
        print(payload)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
