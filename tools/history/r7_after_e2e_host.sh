#!/bin/bash
# Archived: produced the logs under results/qemu/ for the image of its day (HAM, older policy names).
# Kept so those logs can be traced; the current image is driven by tools/demo_all_host.sh.
# r7 phase A: secure -P 21 image ifs-r7b (sshd may setuid to login users), new binaries, attack from a qnxuser login.
# r7 phase B: plain -P 21 image ifs-cap.bin, slm restart of bolusguard -> SUPERVISOR_RESTARTED?
B=$(cd "$(dirname "$0")/.." && pwd); R=$B/results/qemu/r7
O="-i ${BG_KEY:?set BG_KEY} -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR -o ConnectTimeout=3"
boot() {
  cd "${BG_VM_DIR:?set BG_VM_DIR}"; [ -f output/qemu.pid ] && kill $(cat output/qemu.pid) 2>/dev/null; sleep 2
  qemu-system-x86_64 -pidfile output/qemu.pid -nographic -serial file:output/serial.log -monitor none -m 1G -smp 2 --enable-kvm --cpu host -drive file=output/disk-qemu,format=raw,if=ide,id=drv0 -netdev user,id=net0,hostfwd=tcp:127.0.0.1:8022-:22 -device virtio-net-pci,netdev=net0 -object rng-random,filename=/dev/urandom,id=rng0 -device virtio-rng-pci,rng=rng0 -kernel output/$1 > output/qemu.out 2>&1 &
  for i in $(seq 1 40); do ssh -p ${BG_VM_PORT:-8022} $O root@127.0.0.1 true 2>/dev/null && break; sleep 1; done
}
boot ifs-r7b.bin
ssh -p ${BG_VM_PORT:-8022} $O root@127.0.0.1 "mkdir -p /data/bg/tools"
scp -P 8022 $O $B/out/nto-x86_64/bolusguard $B/out/nto-x86_64/pumpd root@127.0.0.1:/data/bg/bin/
scp -P 8022 $O $B/tools/attack_unpriv_qnx.sh $B/tools/slm_crashloop_qnx.sh root@127.0.0.1:/data/bg/tools/
L=$R/attack-unpriv-login.log bash $B/tools/attack_unpriv_host.sh
ssh -p ${BG_VM_PORT:-8022} $O root@127.0.0.1 "slog2info | grep -E 'transition|type transition|running as uid' | tail -6" > $R/transition-after-fix.log 2>&1
boot ifs-cap.bin
{ echo "== plain -P 21 image (ifs-cap.bin), slm -R 600/min, 1 kill of bolusguard, $(date -u)"; ssh -p ${BG_VM_PORT:-8022} $O root@127.0.0.1 "pidin -p procnto arg | tail -1; cd /data/bg; sh tools/slm_crashloop_qnx.sh 600/min 1"; } > $R/slm-restart-alarm.log 2>&1
kill $(cat "$BG_VM_DIR"/output/qemu.pid); echo "VM stopped $(date -u)" >> $R/slm-restart-alarm.log
