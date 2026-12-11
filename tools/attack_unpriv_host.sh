#!/bin/bash
# A real unprivileged ssh login (qnxuser, uid 1000) against the secure -P 21 image: FIFO 63/21/20
# probes, then 4 x FIFO 20 spinners for 10 s while root runs S18 typed and non-root
# (tools/attack_unpriv_qnx.sh) and samples pidin at priority 63.
#   BG_VM_PORT=<port> BG_KEY=<private key> L=<log> bash tools/attack_unpriv_host.sh
set -uo pipefail
source "$(dirname "$0")/vm_env.sh"
L=${L:?set L to the log file}
echo "== $(date -u)  host uptime: $(uptime)" > "$L"
bg_root "sh /data/bg/tools/stack_stop_qnx.sh" >> "$L" 2>&1
echo "== qnxuser login: id, and FIFO 63 / 21 / 20 probes (1 thread, 1 s each)" >> "$L"
timeout 40 ssh -n -p "$BG_VM_PORT" $BG_SSH_OPTS qnxuser@127.0.0.1 "id; cd /data/bg; for p in 63 21 20; do echo \"-- prio \$p\"; bin/bgload --threads 1 --prio \$p --seconds 1; echo rc=\$?; done" >> "$L" 2>&1
timeout 120 ssh -n -p "$BG_VM_PORT" $BG_SSH_OPTS root@127.0.0.1 "cd /data/bg; on -T bg_harness_t /bin/sh /data/bg/tools/attack_unpriv_qnx.sh" > "$L.root" 2>&1 &
R=$!
sleep 5
echo "== qnxuser: 4 threads SCHED_FIFO 20 for 10 s ($(date -u))" >> "$L"
timeout 60 ssh -n -p "$BG_VM_PORT" $BG_SSH_OPTS qnxuser@127.0.0.1 "cd /data/bg; bin/bgload --threads 4 --prio 20 --seconds 10; echo rc=\$?" >> "$L" 2>&1
echo "== qnxuser session back ($(date -u))" >> "$L"
wait $R
echo "== root (bg_harness_t) side" >> "$L"
cat "$L.root" >> "$L" && rm -f -- "$L.root"
