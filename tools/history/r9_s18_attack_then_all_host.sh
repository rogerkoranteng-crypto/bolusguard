#!/bin/bash
# Archived: produced the logs under results/qemu/ for the image of its day (HAM, older policy names).
# Kept so those logs can be traced; the current image is driven by tools/demo_all_host.sh.
# r9, one boot of the secure image: S18 with a qnxuser (uid 1000, real ssh login) 4 x FIFO 20 storm
# spanning the run, then all 22 scenarios. BG_VM_PORT=<port> OUT=<results dir>
P=${BG_VM_PORT:-8022}; OUT=${OUT:?}
O="-i ${BG_KEY:?set BG_KEY} -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR -o ConnectTimeout=5"
D=$(cd "$(dirname "$0")" && pwd)
A=$OUT/s18-under-qnxuser-attack.log
echo "== $(date -u) host uptime: $(uptime)" > $A
timeout 30 ssh -p $P $O qnxuser@127.0.0.1 "id" >> $A 2>&1
# The S18 ssh session must exist before the storm: during it new ssh connections time out (sshd < 20).
echo "== S18 starts ($(date -u))" >> $A
L=$OUT/s18-run.log BG_VM_PORT=$P bash $D/e2e_all_r8b_host.sh S18-clean-day.scn &
E=$!
sleep 4
echo "== qnxuser storm: 4 x SCHED_FIFO 20 for 20 s ($(date -u))" >> $A
timeout 150 ssh -p $P $O qnxuser@127.0.0.1 "cd /data/bg; export LD_LIBRARY_PATH=/data/bg/lib; date; bin/bgload --threads 4 --prio 20 --seconds 20; echo storm rc=\$?; date" > $OUT/s18-storm.txt 2>&1 &
S=$!
wait $E
echo "== S18 done ($(date -u))" >> $A
cat $OUT/s18-run.log >> $A
wait $S; echo "== qnxuser storm side" >> $A; cat $OUT/s18-storm.txt >> $A
L=$OUT/e2e-all-22.log BG_VM_PORT=$P bash $D/e2e_all_r8b_host.sh $(ls $D/../scenarios | grep scn$)
echo "== finished $(date -u)" >> $OUT/e2e-all-22.log
