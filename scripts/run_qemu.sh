#!/usr/bin/env bash
# Boots the mkqnximage QEMU image (built on the Windows SDP host) inside WSL2 with KVM.
# Mirrors mkqnximage/qemu/runimage, but uses QEMU user networking with an ssh port
# forward (host 2222 -> target 22) instead of a host bridge.
# Usage (inside WSL): scripts/run_qemu.sh [start|stop|status]
set -euo pipefail
VM_DIR=${VM_DIR:-/mnt/c/Users/coled/qnxvm/tw_qemu}
CPUS=${CPUS:-4}
RAM=${RAM:-1G}
SSH_PORT=${SSH_PORT:-2222}
cd "$VM_DIR"

case "${1:-start}" in
start)
    if [ -f output/qemu.pid ] && kill -0 "$(cat output/qemu.pid)" 2>/dev/null; then
        echo "already running, pid $(cat output/qemu.pid)"; exit 0
    fi
    if [ -w /dev/kvm ]; then ACCEL=(-enable-kvm -cpu host); echo "accel: KVM"
    else ACCEL=(-cpu max); echo "accel: TCG (no writable /dev/kvm), timing will be noisy"; fi
    qemu-system-x86_64 \
        -smp "$CPUS" "${ACCEL[@]}" -m "$RAM" \
        -kernel output/ifs.bin \
        -drive file=output/disk-qemu.vmdk,if=ide,id=drv0 \
        -netdev user,id=net0,hostfwd=tcp::"$SSH_PORT"-:22 \
        -device virtio-net-pci,netdev=net0 \
        -object rng-random,filename=/dev/urandom,id=rng0 -device virtio-rng-pci,rng=rng0 \
        -display none \
        -chardev socket,id=ser0,path=/tmp/tw_serial.sock,server=on,wait=off,logfile=output/serial.log \
        -serial chardev:ser0 \
        -pidfile output/qemu.pid -daemonize
    echo "started, pid $(cat output/qemu.pid), ssh on localhost:$SSH_PORT"
    ;;
stop)
    [ -f output/qemu.pid ] && kill "$(cat output/qemu.pid)" && rm -f output/qemu.pid && echo stopped || echo "not running"
    ;;
status)
    [ -f output/qemu.pid ] && kill -0 "$(cat output/qemu.pid)" 2>/dev/null && echo "running pid $(cat output/qemu.pid)" || echo "not running"
    ;;
esac
