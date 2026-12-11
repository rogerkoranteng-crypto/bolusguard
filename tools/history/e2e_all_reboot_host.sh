#!/bin/bash
# Archived: produced the logs under results/qemu/ for the image of its day (HAM, older policy names).
# Kept so those logs can be traced; the current image is driven by tools/demo_all_host.sh.
# one reboot per scenario: typed children cannot be killed from sshd_t
L=$(cd "$(dirname "$0")/.." && pwd)/results/qemu/r6/e2e-all-typed-users.log
cd "${BG_VM_DIR:?set BG_VM_DIR}"
O="-i ${BG_KEY:?set BG_KEY} -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR -o ConnectTimeout=3"
echo "== bg-e2e --users yes --typed, secure -P 21 IFS, one boot per scenario, $(date -u)" > $L
for sc in "$@"; do
  [ -f output/qemu.pid ] && kill $(cat output/qemu.pid) 2>/dev/null; sleep 1
  qemu-system-x86_64 -pidfile output/qemu.pid -nographic -serial file:output/serial.log -monitor none -m 1G -smp 2 --enable-kvm --cpu host -drive file=output/disk-qemu,format=raw,if=ide,id=drv0 -netdev user,id=net0,hostfwd=tcp:127.0.0.1:8022-:22 -device virtio-net-pci,netdev=net0 -object rng-random,filename=/dev/urandom,id=rng0 -device virtio-rng-pci,rng=rng0 -kernel output/ifs.bin > output/qemu.out 2>&1 &
  for i in $(seq 1 40); do ssh -p ${BG_VM_PORT:-8022} $O root@127.0.0.1 true 2>/dev/null && break; sleep 1; done
  echo "=== $sc" >> $L
  timeout 90 ssh -p ${BG_VM_PORT:-8022} $O root@127.0.0.1 "cd /data/bg; export LD_LIBRARY_PATH=/data/bg/lib; bin/bg-e2e --bin /data/bg/bin --data data --users yes --typed --timeout-s 60 scenarios/$sc; echo rc=\$?" >> $L 2>&1
done
echo "== done $(date -u)" >> $L
