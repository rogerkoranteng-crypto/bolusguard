#!/bin/bash
# Archived: produced the logs under results/qemu/ for the image of its day (HAM, older policy names).
# Kept so those logs can be traced; the current image is driven by tools/demo_all_host.sh.
# r8: uid-1000 attack from a REAL qnxuser ssh login. The boot sshd closes qnxuser sessions, so a second
# sshd is started from the root ssh shell on target port 2298 and reached through ssh -L 2298.
L=${L:-$(cd "$(dirname "$0")/.." && pwd)/results/qemu/r8/attack-qnxuser-login.log}
O="-i ${BG_KEY:?set BG_KEY} -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR -o ConnectTimeout=5"
( timeout 150 ssh -p ${BG_VM_PORT:-8022} $O -L 2298:127.0.0.1:2298 root@127.0.0.1 "/system/bin/sshd -D -e -p 2298 -f /system/etc/ssh/sshd_config" > /tmp/bg-sshd2-atk.txt 2>&1 & )
sleep 4
echo "== $(date -u)  host uptime: $(uptime)" > $L
timeout 120 ssh -p ${BG_VM_PORT:-8022} $O root@127.0.0.1 "cd /data/bg; on -T bg_harness_t /bin/sh /data/bg/tools/attack_unpriv_qnx.sh" > /tmp/bg-atk-root8.txt 2>&1 &
R=$!
sleep 3
echo "== qnxuser ssh login (port 2298): 4 threads SCHED_FIFO 20 for 10 s ($(date -u))" >> $L
timeout 60 ssh -p 2298 $O qnxuser@127.0.0.1 "id; cd /data/bg; export LD_LIBRARY_PATH=/data/bg/lib; bin/bgload --threads 4 --prio 20 --seconds 10; echo rc=\$?" >> $L 2>&1
echo "== qnxuser session back ($(date -u))" >> $L
wait $R
echo "== root (bg_harness_t) side" >> $L
cat /tmp/bg-atk-root8.txt >> $L
