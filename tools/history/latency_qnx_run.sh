#!/bin/sh
# Archived: produced the logs under results/qemu/ for the image of its day (HAM, older policy names).
# Kept so those logs can be traced; the current image is driven by tools/demo_all_host.sh.
# ON THE QNX TARGET as root, from /data/bg: phases 1 (idle) and 2 (4 x FIFO 30 load) of
# tools/latency_qnx.sh with the binaries in /data/bg/bin. Kernel traces in /tmp/{idle,load}.kev.
cd /data/bg; export LD_LIBRARY_PATH=/data/bg/lib; B=/data/bg/bin
mkdir -p /tmp/bglat
$B/pumpd --prio 55 --run /tmp/bglat & PP=$!
sleep 0.5
$B/bolusguard --policy /data/bg/bench.prof --prio 50 --run /tmp/bglat & PG=$!
sleep 0.5
tracelogger -n 0 -s 8 -f /tmp/idle.kev & TL=$!
sleep 0.5
echo "== idle"; on -p 40 $B/dosectl --bench 20000 --gap-us 200 --run /tmp/bglat
wait $TL
on -p 30 $B/bgload --threads 4 --prio 30 --seconds 12 & PL=$!
sleep 0.5
tracelogger -n 0 -s 8 -f /tmp/load.kev & TL=$!
sleep 0.5
echo "== load 4 x FIFO 30"; on -p 40 $B/dosectl --bench 20000 --gap-us 200 --run /tmp/bglat
wait $TL; wait $PL
kill $PG $PP 2>/dev/null; sleep 0.3
ls -l /tmp/idle.kev /tmp/load.kev
