#!/bin/bash
# Ablation: what procnto -P 21 adds. The same image booted twice: ifs-cap.bin (procnto -P 21, shipped) and
# ifs.bin (identical build file without -P). Each time, after slm has the stack up, qnxuser starts two
# SCHED_FIFO 63 spinning threads for 5 s (one per vCPU), and the host asks root for /dev/pump0 every 5 s.
# The VM is stopped by its pidfile after each run.
#   BG_VM_DIR=<image dir> BG_VM_PORT=<port> BG_KEY=<key> bash tools/ab_cap_host.sh > results/qemu/first/priority-cap.log
set -uo pipefail
source "$(dirname "$0")/vm_env.sh"
: "${BG_VM_DIR:?}"
D=$(dirname "$0")
stop_vm() { [ -f "$BG_VM_DIR/output/qemu.pid" ] && kill "$(cat "$BG_VM_DIR/output/qemu.pid")" 2>/dev/null; sleep 2; }
for IFS_BIN in ifs-cap.bin ifs.bin; do
  echo "== boot $IFS_BIN"
  stop_vm
  BG_IFS=$IFS_BIN bash "$D/boot_secure_host.sh" >/dev/null; bg_wait_ssh || { echo "no ssh"; continue; }
  sleep 10
  bg_root "pidin -p 1 arg | tail -1; head -2 /dev/pump0; /data/bg/bin/bgprobe status"
  echo "-- $(date -u +%T) qnxuser: 2 x SCHED_FIFO 63 for 5 s"
  timeout 20 ssh -n -p "$BG_VM_PORT" $BG_SSH_OPTS qnxuser@127.0.0.1 "/data/bg/bin/bgload --threads 2 --prio 63 --seconds 5; echo bgload rc=\$?" &
  sleep 1
  for k in $(seq 1 12); do
    r=$(timeout 6 ssh -n -p "$BG_VM_PORT" $BG_SSH_OPTS -o ConnectTimeout=5 root@127.0.0.1 "grep -E '^(motor|dead-man|stall)' /dev/pump0 | tr '\n' ' '; /data/bg/bin/bgprobe status | cut -c1-60" 2>/dev/null) \
      && echo "$(date -u +%T) root answered: $r" || echo "$(date -u +%T) no answer within 6 s"
    sleep 4
  done
  wait
  stop_vm
done
