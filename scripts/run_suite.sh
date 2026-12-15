#!/usr/bin/env bash
# Runs every mode REPS times on the QNX target (interleaved, so drift hits all modes
# equally) and pulls every JSONL into data/runs/. Run inside WSL.
# Usage: [DEST=dir] scripts/run_suite.sh [reps]
set -euo pipefail
cd "$(dirname "$0")/.."
REPS=${1:-5}
DEST=${DEST:-data/runs}
SUITE=$(date -u +%Y%m%dT%H%M%SZ)
for rep in $(seq 1 "$REPS"); do
    for mode in baseline uncontained warden sporadic_static naive_demote; do
        id="${SUITE}_${mode}_r${rep}"
        echo "== $id"
        bash scripts/run_mode.sh "$mode" "$id" "$DEST" || echo "  run $id FAILED (kept whatever was written)"
    done
done
echo "suite $SUITE done"
