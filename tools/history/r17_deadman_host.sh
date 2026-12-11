#!/bin/bash
# Archived: produced the logs under results/qemu/ for the image of its day (HAM, older policy names).
# Kept so those logs can be traced; the current image is driven by tools/demo_all_host.sh.
# r17 driver: fresh boot of the r17 image, then tools/r17_deadman_qnx.sh with a qnxuser storm in the middle.
#   BG_VM_DIR=<vm> BG_VM_PORT=<port> MODE=kill|nokill OUT=<log> bash tools/r17_deadman_host.sh
set -u; P=${BG_VM_PORT:?}; V=${BG_VM_DIR:?}; REPO=$(cd "$(dirname "$0")/.." && pwd)
O="-i ${BG_KEY:?set BG_KEY} -o IdentitiesOnly=yes -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR -o ConnectTimeout=10"
[ -f $V/output/qemu.pid ] && kill $(cat $V/output/qemu.pid); sleep 3
(cd $V && BG_VM_DIR=$V BG_VM_PORT=$P setsid -f bash $REPO/tools/boot_secure_host.sh >/dev/null)
for i in $(seq 60); do grep -q "Startup complete" $V/output/serial.log 2>/dev/null && break; sleep 2; done
for i in $(seq 30); do ssh -n -p $P $O root@127.0.0.1 true 2>/dev/null && break; sleep 1; done
scp -q -P $P $O $REPO/tools/r17_deadman_qnx.sh $REPO/tools/demo_start_qnx.sh $REPO/tools/demo_killsup_qnx.sh $REPO/tools/demo_hang_qnx.sh root@127.0.0.1:/data/bg/tools/
echo "== $MODE, fresh boot, $(date -u)" > $OUT
ssh -n -p $P $O root@127.0.0.1 "sh /data/bg/tools/r17_deadman_qnx.sh $MODE" >> $OUT 2>&1 &
R=$!
sleep 9
ssh -n -p $P $O qnxuser@127.0.0.1 "id; cd /data/bg; LD_LIBRARY_PATH=/data/bg/lib nohup bin/bgload --threads 4 --prio 19 --seconds 20 > /dev/null 2>&1 & echo storm started \$(date +%T)" >> $OUT.storm 2>&1
wait $R
