#!/usr/bin/env bash
# Copies the qcc-built binary to the QNX target (ssh alias "qnx", see docs/qnx-setup.md). Run inside WSL.
set -euo pipefail
cd "$(dirname "$0")/.."
file build/threadwarden
ssh -T -n qnx "mkdir -p /data/home/root/tw_runs"
scp -q build/threadwarden qnx:/data/home/root/threadwarden
ssh -T -n qnx "chmod +x /data/home/root/threadwarden && ls -l /data/home/root/threadwarden"
