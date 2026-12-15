#!/usr/bin/env python3
"""Prints the README results table from data/runs/index.json (verified runs only)."""
import json
import sys
from pathlib import Path

idx = json.loads((Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parent.parent / "data/runs/index.json").read_text())
order = ["baseline", "uncontained", "warden", "sporadic_static", "naive_demote"]


def f(s, key, scale=1.0, fmt="{:.2f}"):
    v = s.get(key) if s else None
    if not v:
        return "n/a"
    return f"{fmt.format(v['mean'] * scale)} (worst {fmt.format(v['worst'] * scale)})"


print("| Mode | n | Post-injection miss rate | Post-containment miss rate | Worst lateness (ms) | Detection (ms) | Containment (ms) | Perception p99 (ms) | Robot overshoot (m) |")
print("|---|---|---|---|---|---|---|---|---|")
for m in order:
    s = idx["by_mode"].get(m)
    if not s:
        continue
    pim = f(s, "post_injection_miss_rate", 100, "{:.1f}%")
    pcm = f(s, "post_containment_miss_rate", 100, "{:.1f}%")
    ov = s.get("overshoot_m")
    ovs = f"{ov['mean']:+.3f} (worst {ov['max']:+.3f})" if ov else "n/a"
    print(f"| `{m}` | {s['n']} | {pim} | {pcm} | {f(s, 'worst_lateness_ns', 1e-6)} | {f(s, 'detection_latency_ns', 1e-6, '{:.1f}')} | "
          f"{f(s, 'containment_latency_ns', 1e-6, '{:.1f}')} | {f(s, 'perception_p99_ns', 1e-6)} | {ovs} |")
excl = {m: s["excluded_runs"] for m, s in idx["by_mode"].items() if s["excluded_runs"]}
print(f"\nRuns excluded (incomplete or host/target mismatch): {excl or 'none'}")
