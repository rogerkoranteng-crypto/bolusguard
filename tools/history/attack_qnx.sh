#!/bin/sh
# Archived: produced the logs under results/qemu/ for the image of its day (HAM, older policy names).
# Kept so those logs can be traced; the current image is driven by tools/demo_all_host.sh.
# ON THE QNX TARGET as root, from /data/bg (binaries in bin/, data/, scenarios/).
# Starts pumpd, bolusguard, cgmfeed and dosectl on a real recording, then has uid 1000 (an
# ordinary user) spin two SCHED_FIFO 63 threads for 5 s - one per vCPU - and reports what the
# pump and the supervisor saw.   usage: attack_qnx.sh [--no-watchdog]
cd /data/bg; export LD_LIBRARY_PATH=/data/bg/lib
R=1001_0_20210730
mkdir -p /tmp/bgatk
./bin/pumpd --prio 55 "$@" --run /tmp/bgatk & PP=$!
sleep 0.5
./bin/bolusguard --policy data/profiles/$R.prof --prio 50 --run /tmp/bgatk & PG=$!
sleep 0.5
./bin/cgmfeed --recording data/replay/$R.csv --prio 40 --run /tmp/bgatk & PC=$!
./bin/dosectl --scenario scenarios/S18-clean-day.scn --recording data/replay/$R.csv --profile data/profiles/$R.prof --run /tmp/bgatk & PD=$!
sleep 4
echo "== before attack"; cat /dev/pump0; ./bin/bgprobe status
echo "== uid 1000: 2 threads SCHED_FIFO 63 for 5 s"
date
on -u 1000:1000 ./bin/bgload --threads 2 --prio 63 --seconds 5
date
sleep 2
echo "== after attack"; cat /dev/pump0; ./bin/bgprobe status; ./bin/bgprobe events 12
slog2info | grep -E "stall|dead-man|Pump stopped" | tail -5
kill $PD $PC $PG $PP 2>/dev/null; sleep 0.3
