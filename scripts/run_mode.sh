#!/usr/bin/env bash
# Runs one threadwarden mode on the QNX target and pulls the JSONL back. Run inside WSL.
# Usage: scripts/run_mode.sh <mode> <run_id> <dest_dir> [extra threadwarden args...]
# While the run is in flight it probes the target shell over ssh at t=5 s (mid-runaway)
# and prints the round-trip time, to confirm the target stays usable.
set -euo pipefail
cd "$(dirname "$0")/.."
mode=$1; run_id=$2; dest=$3; shift 3
VIRT=${VIRT:-QEMU+KVM (nested under WSL2/Hyper-V)}
mkdir -p "$dest"

(
    sleep 5.2
    t0=$(date +%s%N)
    if timeout 10 ssh -T -n qnx "true" 2>/dev/null; then
        echo "  shell probe during run: ok in $(( ($(date +%s%N) - t0) / 1000000 )) ms"
    else
        echo "  shell probe during run: FAILED"
    fi
) &
probe=$!

ssh -T -n qnx "cd /data/home/root/tw_runs && /data/home/root/threadwarden --mode=$mode --run-id=$run_id --virt='$VIRT' --out=$run_id.jsonl $*"
wait $probe
scp -q "qnx:/data/home/root/tw_runs/$run_id.jsonl" "$dest/$run_id.jsonl"
# The target disk is small (61 MB): drop its copy once the local one is confirmed identical.
remote=$(ssh -T -n qnx "cksum /data/home/root/tw_runs/$run_id.jsonl" | awk '{print $1, $2}')
if [ "$remote" = "$(cksum "$dest/$run_id.jsonl" | awk '{print $1, $2}')" ]; then
    ssh -T -n qnx "rm -f /data/home/root/tw_runs/$run_id.jsonl"
else
    echo "  WARNING: checksum mismatch, copy kept on target" >&2
fi
python3 - "$dest/$run_id.jsonl" <<'EOF'
import json, sys
ev = [json.loads(l) for l in open(sys.argv[1])]
for e in ev:
    if e["event"] in ("runaway_detected", "containment_applied", "containment_failed", "run_error"):
        e2 = {k: v for k, v in e.items() if k not in ("schema_version", "run_id", "mode", "target")}
        print("  ", json.dumps(e2))
last = ev[-1]
if last["event"] == "run_completed":
    s = last["summary"]; c = s["controller"]; r = s["robot"]; w = s["warden"]
    print(f"   controller: releases={c['releases']} misses={c['misses']} (late={c['late_executions']}, skipped={c['missed_releases']}) "
          f"miss_rate={c['miss_rate']:.3f} worst_lateness_ms={c['worst_lateness_ns']/1e6:.2f}")
    for k in ("pre_injection", "post_injection", "post_containment"):
        if c.get(k): print(f"   {k}: {c[k]['misses']}/{c[k]['releases']} missed")
    print(f"   perception: burst p99_ms={s['perception']['burst_latency_ns']['p99']/1e6 if s['perception']['burst_latency_ns'] else None} "
          f"util_pre={s['perception']['util_mean_pre_injection']:.3f} util_post={s['perception']['util_mean_post_injection']}")
    print(f"   warden: detect_ms={w['detection_latency_ns']/1e6:.1f} contain_ms={w['containment_latency_ns']/1e6:.1f} readback={w['perception_policy_readback']}")
    print(f"   robot: final_x={r['final_x_m']} overshoot={r['overshoot_m']} brake_t_s={r['brake_t_ns']/1e9:.3f}")
else:
    print("   RUN INCOMPLETE:", last["event"])
EOF
