#!/bin/bash
# Archived: produced the logs under results/qemu/ for the image of its day (HAM, older policy names).
# Kept so those logs can be traced; the current image is driven by tools/demo_all_host.sh.
# r8: secure -P 21 IFS ifs-r8.bin (fixed-priority channels, dosectl FIFO 30). Boot, copy new binaries,
# uid-1000 4x FIFO 20 attack during S18 (on -u fallback), qnxuser login diagnosis. VM left running.
B=$(cd "$(dirname "$0")/.." && pwd); R=$B/results/qemu/r8
O="-i ${BG_KEY:?set BG_KEY} -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR -o ConnectTimeout=3"
cd "${BG_VM_DIR:?set BG_VM_DIR}"; [ -f output/qemu.pid ] && kill $(cat output/qemu.pid) 2>/dev/null; sleep 2
qemu-system-x86_64 -pidfile output/qemu.pid -nographic -serial file:output/serial.log -monitor none -m 1G -smp 2 --enable-kvm --cpu host -drive file=output/disk-qemu,format=raw,if=ide,id=drv0 -netdev user,id=net0,hostfwd=tcp:127.0.0.1:8022-:22 -device virtio-net-pci,netdev=net0 -object rng-random,filename=/dev/urandom,id=rng0 -device virtio-rng-pci,rng=rng0 -kernel output/ifs-r8.bin > output/qemu.out 2>&1 &
for i in $(seq 1 60); do ssh -p ${BG_VM_PORT:-8022} $O root@127.0.0.1 true 2>/dev/null && break; sleep 1; done
echo "booted $(date -u)"
scp -P 8022 $O $B/out/nto-x86_64/{bolusguard,pumpd,dosectl,cgmfeed,bg-e2e,bgload} root@127.0.0.1:/data/bg/bin/
scp -P 8022 $O $B/tools/attack_unpriv_qnx.sh root@127.0.0.1:/data/bg/tools/
L=$R/attack-uid1000-on-u.log bash $B/tools/attack_onu_host.sh
sed -i '1s#^#NOTE: r8 image ifs-r8.bin; commands ran as on -u 1000:1000 from the root ssh shell (sshd_t), labels say qnxuser.\n#' $R/attack-uid1000-on-u.log
{ echo "== qnxuser login diagnosis $(date -u)"
  ssh -p ${BG_VM_PORT:-8022} $O root@127.0.0.1 "grep -E '^(qnxuser|root):' /etc/passwd; ls -ld /data/home /data/home/qnxuser /data/home/qnxuser/.ssh /data/home/qnxuser/.ssh/authorized_keys 2>&1; ls -l /dev/ptyp0 /dev/ttyp0; secpolgenerate 2>&1 | head -1; on -u 1000:1000 /bin/sh -c 'id; echo HOME ok' 2>&1"
  echo "-- ssh -v qnxuser"; timeout 20 ssh -v -p 8022 $O qnxuser@127.0.0.1 id 2>&1 | grep -E 'Authenticated|debug1: (Sending command|channel|client_input|Exit)|closed|id=' | head -15
  echo "-- slog2 after login attempt"; ssh -p ${BG_VM_PORT:-8022} $O root@127.0.0.1 "slog2info | grep -iE 'sshd|secpol|denied|EPERM' | tail -15"
} > $R/qnxuser-login-diag.log 2>&1
echo done $(date -u)
