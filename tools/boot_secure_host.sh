#!/bin/bash
# Boot the image made by make_secure_image_host.sh (KVM, 2 vCPUs, 1 GB, user-mode networking).
#   BG_VM_DIR=<dir> [BG_VM_PORT=<host ssh port>] bash tools/boot_secure_host.sh
# BG_IFS=ifs.bin boots the same image without procnto -P 21 (the cap ablation, tools/ab_cap_host.sh).
# Stop it with: kill $(cat $BG_VM_DIR/output/qemu.pid)
set -euo pipefail
source "$(dirname "$0")/vm_env.sh"
: "${BG_VM_DIR:?}"
cd "$BG_VM_DIR"
qemu-system-x86_64 -pidfile output/qemu.pid -nographic -chardev socket,id=s0,path=output/serial.sock,server=on,wait=off,logfile=output/serial.log -serial chardev:s0 -monitor none \
  -m 1G -smp 2 --enable-kvm --cpu host -drive file=output/disk-qemu,format=raw,if=ide,id=drv0 \
  -netdev user,id=net0,hostfwd=tcp:127.0.0.1:${BG_VM_PORT}-:22 -device virtio-net-pci,netdev=net0 \
  -object rng-random,id=bgrng,filename=/dev/urandom -device virtio-rng-pci,rng=bgrng \
  -kernel output/${BG_IFS:-ifs-cap.bin} > output/qemu.out 2>&1 &
echo "booting on ssh port $BG_VM_PORT; stop with: kill \$(cat $BG_VM_DIR/output/qemu.pid)"
