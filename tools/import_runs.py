#!/usr/bin/env python3
"""Host-side verification for ThreadWarden runs.

For every data/runs/*.jsonl file: validate every line against schema v1, recompute the
controller, perception, warden and robot metrics independently from the raw events, compare
them with the on-target run_completed summary, and write data/runs/index.json with a SHA-256
per file. Runs that are incomplete or disagree with the target are flagged, never averaged in.

Usage: python3 tools/import_runs.py [runs_dir]
"""
from __future__ import annotations

import hashlib
import json
import math
import statistics
import sys
from pathlib import Path

SCHEMA_VERSION = 1
COMMON = {"schema_version": int, "run_id": str, "mode": str, "target": str, "t_ns": int, "event": str}
EVENT_FIELDS = {
    "run_started": {"target_info": dict, "config": dict},
    "thread_started": {"thread": str, "core": int, "runmask_rc": int, "runmask_readback": int, "sched": dict},
    "cycle": {"cycle_idx": int, "release_ns": int, "start_ns": int, "end_ns": int, "jitter_ns": int, "lateness_ns": int,
              "deadline_miss": bool, "missed_releases": int, "robot_x_m": float, "robot_v_mps": float, "brake": bool},
    "perception_burst": {"release_ns": int, "end_ns": int, "latency_ns": int},
    "perception_window": {"cpu_ns": int, "wall_ns": int, "util": float, "policy": str},
    "bug_injected": {},
    "runaway_detected": {"detection_latency_ns": int, "util": float, "consecutive_windows": int},
    "containment_requested": {"requested": dict},
    "containment_applied": {"rc": int, "containment_latency_ns": int, "readback": dict},
    "containment_failed": {"rc": int, "readback": dict},
    "run_completed": {"complete": bool, "summary": dict},
    "run_error": {"what": str},
}
MODES = {"baseline", "uncontained", "warden", "sporadic_static", "naive_demote"}


class SchemaError(ValueError):
    pass


def _type_ok(value, typ) -> bool:
    if typ is float:
        return isinstance(value, (int, float)) and not isinstance(value, bool)
    if typ is int:
        return isinstance(value, int) and not isinstance(value, bool)
    return isinstance(value, typ)


def validate_line(line: str, lineno: int = 0) -> dict:
    try:
        ev = json.loads(line)
    except json.JSONDecodeError as e:
        raise SchemaError(f"line {lineno}: not JSON ({e.msg})") from None
    if not isinstance(ev, dict):
        raise SchemaError(f"line {lineno}: not a JSON object")
    for key, typ in COMMON.items():
        if key not in ev:
            raise SchemaError(f"line {lineno}: missing '{key}'")
        if not _type_ok(ev[key], typ):
            raise SchemaError(f"line {lineno}: '{key}' has wrong type")
    if ev["schema_version"] != SCHEMA_VERSION:
        raise SchemaError(f"line {lineno}: schema_version {ev['schema_version']} != {SCHEMA_VERSION}")
    if ev["mode"] not in MODES:
        raise SchemaError(f"line {lineno}: unknown mode '{ev['mode']}'")
    fields = EVENT_FIELDS.get(ev["event"])
    if fields is None:
        raise SchemaError(f"line {lineno}: unknown event '{ev['event']}'")
    for key, typ in fields.items():
        if key not in ev:
            raise SchemaError(f"line {lineno}: {ev['event']} missing '{key}'")
        if not _type_ok(ev[key], typ):
            raise SchemaError(f"line {lineno}: {ev['event']}.{key} has wrong type")
    return ev


def parse_run(text: str) -> list[dict]:
    """Validates every line and enforces run separation: one run_id and one mode per file."""
    events = [validate_line(l, i + 1) for i, l in enumerate(text.splitlines()) if l.strip()]
    if not events:
        raise SchemaError("empty file")
    ids = {e["run_id"] for e in events}
    modes = {e["mode"] for e in events}
    if len(ids) != 1 or len(modes) != 1:
        raise SchemaError(f"file mixes runs: run_ids={sorted(ids)} modes={sorted(modes)}")
    if events[0]["event"] != "run_started":
        raise SchemaError("first event is not run_started")
    return events


def percentile(values: list[int], p: float) -> int:
    """Nearest-rank percentile, the same definition as qnx/src/metrics.c: element ceil(p/100*n)-1."""
    if not values:
        raise ValueError("no values")
    s = sorted(values)
    rank = max(1, math.ceil(p / 100.0 * len(s)))
    return s[rank - 1]


def dist(values: list[int]) -> dict | None:
    if not values:
        return None
    s = sorted(values)
    return {"n": len(s), "min": s[0], "avg": round(sum(s) / len(s), 1), "p50": percentile(s, 50),
            "p95": percentile(s, 95), "p99": percentile(s, 99), "max": s[-1]}


def controller_metrics(cycles: list[dict], period_ns: int, deadline_ns: int, injected_ns: int, contained_ns: int) -> dict:
    """Recomputes deadline metrics. Each skipped release (missed_releases) counts as one miss."""
    execs = late = skipped = 0
    worst = None
    run = max_run = 0
    jitter = []
    win = {"pre": [0, 0], "post": [0, 0], "postc": [0, 0]}

    def classify(release: int, miss: int) -> None:
        if injected_ns < 0 or release + deadline_ns <= injected_ns:
            win["pre"][0] += 1
            win["pre"][1] += miss
        if injected_ns >= 0 and release + deadline_ns > injected_ns:
            win["post"][0] += 1
            win["post"][1] += miss
        if contained_ns >= 0 and release > contained_ns:
            win["postc"][0] += 1
            win["postc"][1] += miss

    for c in cycles:
        k = c["missed_releases"]
        for j in range(k, 0, -1):
            classify(c["release_ns"] - j * period_ns, 1)
        skipped += k
        run += k
        max_run = max(max_run, run)
        execs += 1
        jitter.append(c["jitter_ns"])
        miss = c["lateness_ns"] > 0
        if miss != c["deadline_miss"]:
            raise SchemaError(f"cycle {c['cycle_idx']}: deadline_miss flag disagrees with lateness_ns")
        if c["jitter_ns"] != c["start_ns"] - c["release_ns"]:
            raise SchemaError(f"cycle {c['cycle_idx']}: jitter_ns != start_ns - release_ns")
        if miss:
            late += 1
            run += 1
        else:
            run = 0
        max_run = max(max_run, run)
        worst = c["lateness_ns"] if worst is None else max(worst, c["lateness_ns"])
        classify(c["release_ns"], int(miss))

    releases = execs + skipped
    misses = late + skipped

    def w(key: str, frm: int) -> dict | None:
        if frm < 0:
            return None
        r, m = win[key]
        return {"from_ns": frm, "releases": r, "misses": m, "miss_rate": round(m / r, 6) if r else 0.0}

    return {
        "releases": releases, "executions": execs, "late_executions": late, "missed_releases": skipped,
        "misses": misses, "miss_rate": round(misses / releases, 6) if releases else 0.0,
        "worst_lateness_ns": worst, "max_consecutive_misses": max_run, "jitter_ns": dist(jitter),
        "pre_injection": w("pre", 0), "post_injection": w("post", injected_ns), "post_containment": w("postc", contained_ns),
    }


def analyze(events: list[dict]) -> dict:
    started = events[0]
    cfg = started["config"]
    by = lambda name: [e for e in events if e["event"] == name]
    cycles = by("cycle")
    bugs = by("bug_injected")
    dets = by("runaway_detected")
    applied = by("containment_applied")
    injected = bugs[0]["t_ns"] if bugs else -1
    detected = dets[0]["t_ns"] if dets else -1
    contained = applied[0]["t_ns"] if applied else -1

    ctl = controller_metrics(cycles, cfg["period_ns"], cfg["deadline_ns"], injected, contained)
    windows = by("perception_window")
    pre_u = [e["util"] for e in windows if injected < 0 or e["t_ns"] < injected]
    post_u = [e["util"] for e in windows if injected >= 0 and e["t_ns"] >= injected]
    perception = {
        "burst_latency_ns": dist([e["latency_ns"] for e in by("perception_burst")]),
        "util_mean_pre_injection": round(statistics.fmean(pre_u), 6) if pre_u else 0.0,
        "util_mean_post_injection": round(statistics.fmean(post_u), 6) if post_u else None,
    }
    warden = {
        "injected_ns": injected, "detected_ns": detected,
        "detection_latency_ns": detected - injected if injected >= 0 and detected >= 0 else -1,
        "contained_ns": contained,
        "containment_latency_ns": contained - injected if injected >= 0 and contained >= 0 else -1,
    }
    robot = None
    if cycles:
        last = cycles[-1]
        line = cfg["stop_line_m"]
        if last["brake"]:
            stop_x = last["robot_x_m"] + last["robot_v_mps"] ** 2 / (2 * cfg["brake_mps2"])
            min_d = min([line - c["robot_x_m"] for c in cycles] + [line - stop_x])
            robot = {"stop_line_m": line, "final_x_m": stop_x, "overshoot_m": stop_x - line,
                     "min_distance_to_line_m": min_d, "braked": True}
        else:
            robot = {"stop_line_m": line, "final_x_m": None, "overshoot_m": None, "braked": False}
    return {"controller": ctl, "perception": perception, "warden": warden, "robot": robot}


def compare(host, target, path="summary", tol=2e-4) -> list[str]:
    """Lists every value where host recomputation and the on-target summary disagree."""
    out = []
    if isinstance(host, dict):
        if not isinstance(target, dict):
            return [f"{path}: host has object, target has {target!r}"]
        for k, hv in host.items():
            if k not in target:
                out.append(f"{path}.{k}: missing on target")
            else:
                out += compare(hv, target[k], f"{path}.{k}", tol)
        return out
    numeric = lambda v: isinstance(v, (int, float)) and not isinstance(v, bool)
    if numeric(host) and numeric(target) and (isinstance(host, float) or isinstance(target, float)):
        # The target prints floats with 6 decimals (avg with 1), so allow rounding-level differences only.
        allowed = 0.1 if path.endswith(".avg") else max(tol, 1e-6 * abs(float(host)))
        if abs(float(host) - float(target)) > allowed:
            out.append(f"{path}: host={host} target={target}")
        return out
    if host != target:
        out.append(f"{path}: host={host} target={target}")
    return out


def import_file(p: Path) -> dict:
    raw = p.read_bytes()
    rec = {"file": p.name, "sha256": hashlib.sha256(raw).hexdigest(), "bytes": len(raw)}
    try:
        events = parse_run(raw.decode())
    except (SchemaError, UnicodeDecodeError) as e:
        rec.update(run_id=p.stem, status="invalid", complete=False, verified=False, problems=[str(e)])
        return rec
    first, last = events[0], events[-1]
    rec.update(run_id=first["run_id"], mode=first["mode"], target=first["target"],
               target_info=first["target_info"], config=first["config"])
    try:
        host = analyze(events)
    except (SchemaError, KeyError) as e:
        msg = f"missing field {e}" if isinstance(e, KeyError) else str(e)
        rec.update(status="invalid", complete=False, verified=False, problems=[msg])
        return rec
    complete = last["event"] == "run_completed" and last["complete"] and not last.get("logs_overflow", False)
    problems = []
    if not complete:
        problems.append(f"run incomplete (last event: {last['event']})")
        rec.update(status="incomplete", complete=False, verified=False, problems=problems, host_summary=host)
        return rec
    target = last["summary"]
    mism = compare(host, target)
    ro = target["warden"].get("perception_policy_readback")
    rec.update(status="ok" if not mism else "mismatch", complete=True, verified=not mism, problems=mism,
               host_summary=host, perception_policy_readback=ro)
    threads = {e["thread"]: {"core": e["core"], "runmask_readback": e["runmask_readback"], "sched": e["sched"]}
               for e in events if e["event"] == "thread_started"}
    rec["threads"] = threads
    return rec


def aggregate(runs: list[dict]) -> dict:
    """Per-mode aggregates over verified runs only."""
    out = {}
    for mode in sorted(MODES):
        ok = [r for r in runs if r.get("mode") == mode and r.get("verified")]
        if not ok:
            continue
        def col(fn):
            vals = [fn(r["host_summary"]) for r in ok]
            return [v for v in vals if v is not None]
        def stats(vals, worst=max):
            return {"mean": statistics.fmean(vals), "worst": worst(vals), "min": min(vals), "max": max(vals)} if vals else None
        excluded = [r["run_id"] for r in runs if r.get("mode") == mode and not r.get("verified")]
        out[mode] = {
            "n": len(ok), "excluded_runs": excluded,
            "miss_rate": stats(col(lambda s: s["controller"]["miss_rate"])),
            "misses": stats(col(lambda s: s["controller"]["misses"])),
            "post_injection_miss_rate": stats(col(lambda s: s["controller"]["post_injection"]["miss_rate"] if s["controller"]["post_injection"] else None)),
            "post_containment_miss_rate": stats(col(lambda s: s["controller"]["post_containment"]["miss_rate"] if s["controller"]["post_containment"] else None)),
            "worst_lateness_ns": stats(col(lambda s: s["controller"]["worst_lateness_ns"])),
            "jitter_p99_ns": stats(col(lambda s: s["controller"]["jitter_ns"]["p99"])),
            "detection_latency_ns": stats(col(lambda s: s["warden"]["detection_latency_ns"] if s["warden"]["detection_latency_ns"] >= 0 else None)),
            "containment_latency_ns": stats(col(lambda s: s["warden"]["containment_latency_ns"] if s["warden"]["containment_latency_ns"] >= 0 else None)),
            "perception_p99_ns": stats(col(lambda s: s["perception"]["burst_latency_ns"]["p99"] if s["perception"]["burst_latency_ns"] else None)),
            "overshoot_m": stats(col(lambda s: s["robot"]["overshoot_m"] if s["robot"] else None)),
        }
    return out


def main(argv: list[str]) -> int:
    runs_dir = Path(argv[1]) if len(argv) > 1 else Path(__file__).resolve().parent.parent / "data" / "runs"
    files = sorted(p for p in runs_dir.glob("*.jsonl"))
    bad = [p.name for p in files if p.name.startswith("synthetic_")]
    if bad:
        print(f"refusing: synthetic files in {runs_dir}: {bad}", file=sys.stderr)
        return 2
    runs = [import_file(p) for p in files]
    index = {"schema_version": SCHEMA_VERSION, "runs": runs, "by_mode": aggregate(runs)}
    (runs_dir / "index.json").write_text(json.dumps(index, indent=1), newline="\n")
    for r in runs:
        flag = "OK " if r.get("verified") else r.get("status", "?").upper()
        print(f"{flag:10} {r['run_id']:45} {r.get('mode', '-'):16} {'; '.join(r.get('problems', []))[:150]}")
    n_ok = sum(1 for r in runs if r.get("verified"))
    print(f"{n_ok}/{len(runs)} runs verified; wrote {runs_dir / 'index.json'}")
    return 0 if n_ok == len(runs) else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
