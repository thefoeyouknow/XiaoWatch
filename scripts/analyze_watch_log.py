#!/usr/bin/env python3
r"""
analyze_watch_log.py - Power & Stability Profiler for XiaoWatch /SD:/WATCH.LOG

Usage:
    py -3 scripts/analyze_watch_log.py                  # Analyzes longest/latest soak on D:\WATCH.LOG
    py -3 scripts/analyze_watch_log.py --all            # Compares every soak session >= 1h side-by-side
    py -3 scripts/analyze_watch_log.py path\to\WATCH.LOG
"""
import argparse
import collections
import csv
import os
import re
import sys


def parse_sessions(path):
    lines = []
    if os.path.basename(path).upper() == "WATCH.LOG":
        old_path = os.path.join(os.path.dirname(path), "WATCH.OLD")
        if os.path.exists(old_path):
            with open(old_path, "r", errors="replace") as f:
                lines.extend(f.read().splitlines())
    with open(path, "r", errors="replace") as f:
        lines.extend(f.read().splitlines())
    sessions, cur = [], []
    for ln in lines:
        if "=== BOOT #" in ln:
            if cur:
                sessions.append(cur)
            cur = [ln]
        else:
            cur.append(ln)
    if cur:
        sessions.append(cur)
    return sessions


def session_max_up(sess):
    m = 0
    for ln in sess:
        r = re.search(r"\+(\d+)s\]", ln)
        if r:
            m = max(m, int(r.group(1)))
    return m


def analyze_session(idx, sess):
    tot_up = session_max_up(sess)
    boot_hdr = sess[0] if sess else ""
    faults = [ln for ln in sess if "PREV FAULT:" in ln or "ERR " in ln]

    wakes = collections.Counter()
    wake_slp = []
    hourly_imu = collections.Counter()
    sleep_enters = []
    awake_durations = []
    ble_conn = ble_disc = sd_hb_count = 0
    last_wake_up = None
    last_wake_src = None
    max_filt = 0

    for ln in sess:
        m_up = re.search(r"\[(\d\d:\d\d:\d\d|--:--:--) \+(\d+)s\] (.*)", ln)
        if not m_up:
            continue
        ts, up, msg = m_up.group(1), int(m_up.group(2)), m_up.group(3)
        if msg.startswith("WAKE ("):
            mw = re.search(
                r"WAKE \((\S+)\) slp=(\d+)s tot=(\d+)s tch=(\d+) imu=(\d+) filt=(\d+) batt=(\d+)mV",
                msg,
            )
            if mw:
                src = mw.group(1)
                wakes[src] += 1
                max_filt = max(max_filt, int(mw.group(6)))
                wake_slp.append((up, ts, src, int(mw.group(2)), int(mw.group(3)), int(mw.group(7))))
                if src == "imu" and ts != "--:--:--":
                    hourly_imu[ts[:2]] += 1
                last_wake_up = up
                last_wake_src = src
        elif msg.startswith("SLEEP_HB"):
            sd_hb_count += 1
            mf = re.search(r"filt=(\d+)", msg)
            if mf:
                max_filt = max(max_filt, int(mf.group(1)))
        elif msg.startswith("SLEEP enter"):
            ms = re.search(
                r"idle=(\d+)ms batt=(\d+)mV\((\d+)%\) steps=(\d+) ble=(\d+) vbus=(\d+)", msg
            )
            if ms:
                sleep_enters.append(
                    (
                        up,
                        ts,
                        int(ms.group(1)),
                        int(ms.group(2)),
                        int(ms.group(3)),
                        int(ms.group(4)),
                        int(ms.group(5)),
                        int(ms.group(6)),
                    )
                )
                if last_wake_up is not None:
                    awake_durations.append((last_wake_src, up - last_wake_up, int(ms.group(1))))
                    last_wake_up = None
        elif "BLE connected" in msg:
            ble_conn += 1
        elif "BLE disconnected" in msg:
            ble_disc += 1

    print("=" * 76)
    print(f"SESSION #{idx + 1}: {boot_hdr}")
    print(f"  Uptime: {tot_up}s ({tot_up / 3600:.2f}h) | Lines: {len(sess)} | Faults/Errs: {len(faults)}")
    for fl in faults:
        print(f"    ! {fl}")

    if wake_slp:
        tot_slp = wake_slp[-1][4]
        awake_s = max(0, tot_up - tot_slp)
        print(
            f"  Time budget : sleep={tot_slp / 3600:.2f}h ({100 * tot_slp / max(1, tot_up):.1f}%), "
            f"awake={awake_s / 60:.1f} min ({100 * awake_s / max(1, tot_up):.1f}%)"
        )
    print(
        f"  Wakes       : {dict(wakes)} | IMU filtered={max_filt} | "
        f"BLE conn/disc={ble_conn}/{ble_disc} | SLEEP_HB={sd_hb_count}"
    )

    by_src = collections.defaultdict(list)
    for src, dur, idle in awake_durations:
        by_src[src].append((dur, idle))
    if by_src:
        print("  Awake breakdown by wake source:")
        for src, items in sorted(by_src.items()):
            tot_s = sum(d for d, _ in items)
            no_touch = sum(1 for d, idle in items if d <= (idle / 1000.0) + 2.0)
            print(
                f"    {src:8s}: n={len(items):3d}, total={tot_s / 60:5.1f} min, "
                f"avg={tot_s / len(items):4.1f}s, zero-touch={no_touch}/{len(items)} "
                f"({100 * no_touch / len(items):.0f}%)"
            )

    if hourly_imu:
        top = ", ".join(f"{h}:00={c}" for h, c in hourly_imu.most_common(6))
        print(f"  Peak IMU-wake hours: {top}")

    # Undisturbed sleep stretches >= 1h (handles both 5-min and 30-min SLEEP_HB intervals)
    streaks, cur_s = [], []
    prev_up = None
    for ln in sess:
        m = re.search(
            r"\[(\d\d:\d\d:\d\d) \+(\d+)s\] SLEEP_HB ticks=(\d+) batt=(\d+)mV\((\d+)%\) steps=(\d+) ble=(\d+)",
            ln,
        )
        if m:
            rec = (
                int(m.group(2)),
                m.group(1),
                int(m.group(3)),
                int(m.group(4)),
                int(m.group(5)),
                int(m.group(7)),
            )
            if cur_s and (rec[0] - prev_up) <= 2100:
                cur_s.append(rec)
            else:
                if len(cur_s) >= 2:
                    streaks.append(cur_s)
                cur_s = [rec]
            prev_up = rec[0]
        elif "WAKE (" in ln:
            if len(cur_s) >= 2:
                streaks.append(cur_s)
            cur_s = []
    if len(cur_s) >= 2:
        streaks.append(cur_s)

    long_streaks = [s for s in streaks if (s[-1][0] - s[0][0]) >= 3600]
    if long_streaks:
        print("  Undisturbed sleep stretches (>=1h):")
        for st in long_streaks:
            dt_h = (st[-1][0] - st[0][0]) / 3600.0
            dmv = st[0][3] - st[-1][3]
            dpct = st[0][4] - st[-1][4]
            ble_pct = 100.0 * sum(r[5] for r in st) / len(st)
            print(
                f"    {st[0][1]}->{st[-1][1]} ({dt_h:4.2f}h, {len(st):3d} HBs, ble={ble_pct:3.0f}%): "
                f"{st[0][3]}mV({st[0][4]}%) -> {st[-1][3]}mV({st[-1][4]}%) | "
                f"{dmv:+d}mV ({dmv / dt_h:+.1f}mV/h), {dpct:+d}% ({dpct / dt_h:+.2f}%/h)"
            )

    # Unplugged battery segments (>=1h) tracking USB detached -> next USB attached / end
    segments = []
    cur_seg = None
    for ln in sess:
        m_seg = re.search(r"\[(\d\d:\d\d:\d\d|--:--:--) \+(\d+)s\] (.*)", ln)
        if not m_seg:
            continue
        tod, up, msg = m_seg.group(1), int(m_seg.group(2)), m_seg.group(3)
        if "USB detached" in msg:
            cur_seg = {
                "start_up": up,
                "start_tod": tod,
                "samples": [],
                "imu": 0,
                "tch": 0,
                "ble_d": 0,
            }
            segments.append(cur_seg)
        elif "USB attached" in msg and cur_seg is not None:
            cur_seg["end_up"] = up
            cur_seg["end_tod"] = tod
            cur_seg = None
        elif cur_seg is not None:
            if msg.startswith("WAKE (imu)"):
                cur_seg["imu"] += 1
            elif msg.startswith("WAKE (touch)"):
                cur_seg["tch"] += 1
            elif "BLE disconnected" in msg:
                cur_seg["ble_d"] += 1
            if msg.startswith("SLEEP_HB") or msg.startswith("SLEEP enter"):
                mb = re.search(r"batt=(\d+)mV\((\d+)%\)", msg)
                if mb:
                    cur_seg["samples"].append((up, tod, int(mb.group(1)), int(mb.group(2))))

    long_segs = []
    for sg in segments:
        end_up = sg.get("end_up", sg["samples"][-1][0] if sg["samples"] else sg["start_up"])
        dur_h = (end_up - sg["start_up"]) / 3600.0
        if dur_h >= 1.0 and len(sg["samples"]) >= 2:
            long_segs.append((sg, dur_h))

    if long_segs:
        print("  Unplugged battery segments (>=1h):")
        for sg, dur_h in long_segs:
            settled = [x for x in sg["samples"] if x[0] >= sg["start_up"] + 600]
            if len(settled) < 2:
                settled = sg["samples"]
            a, b = settled[0], settled[-1]
            span_h = (b[0] - a[0]) / 3600.0
            if span_h <= 0:
                continue
            dmv = a[2] - b[2]
            dpct = a[3] - b[3]
            rate = dpct / span_h
            proj = f"~{(100.0 / rate / 24.0):.2f}d" if rate > 0 else "n/a"
            etod = sg.get("end_tod", b[1])
            print(
                f"    {sg['start_tod']}->{etod} ({dur_h:5.2f}h, settled {span_h:5.2f}h): "
                f"{a[2]}mV({a[3]}%) -> {b[2]}mV({b[3]}%) | "
                f"{rate:.2f}%/h ({dmv / span_h:.1f}mV/h, {proj}) | "
                f"imu={sg['imu']} ({sg['imu'] / dur_h:.1f}/h), tch={sg['tch']}, ble_d={sg['ble_d']}"
            )


def analyze_health_csv(root_dir):
    health_path = os.path.join(root_dir, "HEALTH.CSV")
    daily_path = os.path.join(root_dir, "DAILY.CSV")
    found_any = False

    if os.path.exists(health_path):
        found_any = True
        by_day = collections.defaultdict(list)
        with open(health_path, "r", newline="", errors="replace") as f:
            reader = csv.DictReader(f)
            for row in reader:
                d = row.get("date", "").strip()
                if not d:
                    continue
                by_day[d].append(
                    (
                        row.get("time", ""),
                        int(row.get("slot", 0) or 0),
                        int(row.get("steps", 0) or 0),
                        int(row.get("batt_mv", 0) or 0),
                        int(row.get("batt_pct", 0) or 0),
                        int(row.get("charging", 0) or 0),
                    )
                )
        print("=" * 76)
        print(f"HEALTH.CSV ({health_path}) — {sum(len(v) for v in by_day.values())} 10-min buckets across {len(by_day)} day(s)")
        for day in sorted(by_day.keys()):
            rows = sorted(by_day[day], key=lambda r: r[1])
            tot_steps = sum(r[2] for r in rows)
            active = sum(1 for r in rows if r[2] > 0)
            mvs = [r[3] for r in rows if r[3] > 0]
            pcts = [r[4] for r in rows if r[4] > 0]
            batt_str = f"{pcts[0]}%->{pcts[-1]}%" if pcts else "n/a"
            mv_str = f"{mvs[0]}->{mvs[-1]}mV" if mvs else "n/a"
            print(
                f"  {day}: {len(rows):3d} slots ({rows[0][0]}..{rows[-1][0]}) | "
                f"steps={tot_steps:5d} (active={active:2d}) | batt={batt_str} ({mv_str})"
            )
    else:
        print(f"No HEALTH.CSV found at {health_path}")

    if os.path.exists(daily_path):
        found_any = True
        print("=" * 76)
        print(f"DAILY.CSV ({daily_path})")
        with open(daily_path, "r", newline="", errors="replace") as f:
            for row in csv.DictReader(f):
                print(
                    f"  {row.get('date')}: steps={row.get('steps')}/{row.get('goal')} "
                    f"({row.get('goal_pct')}%) | active_slots={row.get('active_slots')} | "
                    f"peak={row.get('peak_hr')}:00 ({row.get('peak_hr_steps')}) | "
                    f"end_batt={row.get('end_mv')}mV ({row.get('end_pct')}%)"
                )

    if not found_any:
        sys.exit(1)


def main():
    ap = argparse.ArgumentParser(description="Analyze XiaoWatch WATCH.LOG & HEALTH.CSV metrics")
    ap.add_argument("path", nargs="?", default=r"D:\WATCH.LOG", help="Path to WATCH.LOG (or drive/dir for --health)")
    ap.add_argument("--all", action="store_true", help="Analyze all sessions >= 1 hour")
    ap.add_argument("--min-hours", type=float, default=1.0, help="Min hours for --all (default: 1.0)")
    ap.add_argument("--health", action="store_true", help="Summarize HEALTH.CSV and DAILY.CSV on SD card")
    args = ap.parse_args()

    if args.health:
        root = args.path if os.path.isdir(args.path) else os.path.dirname(args.path) or "D:\\"
        analyze_health_csv(root)
        return

    if not os.path.exists(args.path):
        print(f"Log file not found: {args.path}")
        sys.exit(1)

    sessions = parse_sessions(args.path)
    if not sessions:
        print("No boot sessions found.")
        sys.exit(1)

    if args.all:
        shown = 0
        for i, s in enumerate(sessions):
            if session_max_up(s) >= args.min_hours * 3600:
                analyze_session(i, s)
                shown += 1
        if shown == 0:
            i = max(range(len(sessions)), key=lambda k: session_max_up(sessions[k]))
            analyze_session(i, sessions[i])
    else:
        # Prefer the most recent session >= 1h, otherwise longest session
        recent_long = [i for i, s in enumerate(sessions) if session_max_up(s) >= 3600]
        idx = recent_long[-1] if recent_long else max(range(len(sessions)), key=lambda k: session_max_up(sessions[k]))
        analyze_session(idx, sessions[idx])


if __name__ == "__main__":
    main()
