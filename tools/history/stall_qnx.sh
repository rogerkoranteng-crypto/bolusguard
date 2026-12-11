#!/bin/sh
# Archived: produced the logs under results/qemu/ for the image of its day (HAM, older policy names).
# Kept so those logs can be traced; the current image is driven by tools/demo_all_host.sh.
# ON THE QNX TARGET as root, from /data/bg. Root-level stall test of the pumpd stall watchdog:
# a ROOT process spins 2 SCHED_FIFO 63 threads (one per vCPU) for 3 s, above the motor tick (55)
# and below the watchdog (100). Expected: "stall watchdog ... motor stopped" and a PUMP_DEADMAN
# alarm in bolusguard. Also checks that uid 1000 cannot open /dev/pump0 (mode 0660 root:root).
cd /data/bg; export LD_LIBRARY_PATH=/data/bg/lib
R=1001_0_20210730
mkdir -p /tmp/bgstall
./bin/pumpd --prio 55 --run /tmp/bgstall & PP=$!
sleep 0.5
./bin/bolusguard --policy data/profiles/$R.prof --prio 50 --run /tmp/bgstall & PG=$!
sleep 0.5
./bin/cgmfeed --recording data/replay/$R.csv --prio 40 --run /tmp/bgstall & PC=$!
./bin/dosectl --scenario scenarios/S18-clean-day.scn --recording data/replay/$R.csv --profile data/profiles/$R.prof --run /tmp/bgstall & PD=$!
sleep 4
echo "== /dev/pump0 as uid 1000"; ls -l /dev/pump0; on -u 1000:1000 cat /dev/pump0; echo "uid1000 open exit=$?"
echo "== before stall"; cat /dev/pump0; ./bin/bgprobe status
echo "== root: 2 threads SCHED_FIFO 63 for 3 s"; date
./bin/bgload --threads 2 --prio 63 --seconds 3
date; sleep 2
echo "== after stall"; cat /dev/pump0; ./bin/bgprobe status; ./bin/bgprobe events 12
slog2info | grep -E "stall|dead-man|Pump stopped|DEADMAN" | tail -6
kill $PD $PC $PG $PP 2>/dev/null; sleep 0.3
