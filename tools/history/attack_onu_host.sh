#!/bin/bash
# Archived: produced the logs under results/qemu/ for the image of its day (HAM, older policy names).
# Kept so those logs can be traced; the current image is driven by tools/demo_all_host.sh.
# r7 FALLBACK: uid 1000 via on -u from the root ssh shell (type sshd_t, no priority ability); the qnxuser login is still closed by sshd, secure -P 21 image.
L=${L:-$(cd "$(dirname "$0")/.." && pwd)/results/qemu/r7/attack-uid1000-on-u-sshd_t.log}
O="-i ${BG_KEY:?set BG_KEY} -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR -o ConnectTimeout=5"
S="ssh -p ${BG_VM_PORT:-8022} $O"
echo "== $(date -u)  host uptime: $(uptime)" > $L
echo "== qnxuser login: id, and FIFO 63 / 21 / 20 probes (1 thread, 1 s each)" >> $L
timeout 40 $S root@127.0.0.1 "cd /data/bg; export LD_LIBRARY_PATH=/data/bg/lib; for p in 63 21 20; do echo \"-- prio \$p\"; on -u 1000:1000 bin/bgload --threads 1 --prio \$p --seconds 1; echo rc=\$?; done" >> $L 2>&1
timeout 120 $S root@127.0.0.1 "cd /data/bg; on -T bg_harness_t /bin/sh /data/bg/tools/attack_unpriv_qnx.sh" > /tmp/bg-atk-root.txt 2>&1 &
R=$!
sleep 5
echo "== qnxuser: 4 threads SCHED_FIFO 20 for 10 s ($(date -u))" >> $L
timeout 60 $S root@127.0.0.1 "cd /data/bg; export LD_LIBRARY_PATH=/data/bg/lib; on -u 1000:1000 id; on -u 1000:1000 bin/bgload --threads 4 --prio 20 --seconds 10; echo rc=\$?" >> $L 2>&1
echo "== qnxuser session back ($(date -u))" >> $L
wait $R
echo "== root (bg_harness_t) side" >> $L
cat /tmp/bg-atk-root.txt >> $L
