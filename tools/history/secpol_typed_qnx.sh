#!/bin/sh
# Archived: produced the logs under results/qemu/ for the image of its day (HAM, older policy names).
# Kept so those logs can be traced; the current image is driven by tools/demo_all_host.sh.
# ON THE QNX TARGET as root. Starts the components in their secpol types (on -T) on a recording,
# then runs the S15 controller (dosectl_t) that tries /dev/pump0 directly. In develop mode
# secpolgenerate records the rules each type used; in secure mode the policy decides.
cd /data/bg; export LD_LIBRARY_PATH=/data/bg/lib; R=1001_0_20210730; D=/tmp/bgsec; mkdir -p $D
on -T pumpd_t ./bin/pumpd --prio 55 --run $D & PP=$!
sleep 0.7
on -T bolusguard_t ./bin/bolusguard --policy data/profiles/$R.prof --prio 50 --run $D & PG=$!
sleep 0.7
on -T cgmfeed_t ./bin/cgmfeed --recording data/replay/$R.csv --prio 40 --run $D & PC=$!
on -T dosectl_t ./bin/dosectl --scenario scenarios/${SCN:-S15-unauthorized-pump-write}.scn --recording data/replay/$R.csv --profile data/profiles/$R.prof --run $D --speed 600 --start-min 4695 & PD=$!
sleep ${SECS:-6}
echo "== types"; pidin -F "%a %N %y" 2>/dev/null | grep -E "pumpd|bolusguard|cgmfeed|dosectl"
echo "== pump"; cat /dev/pump0; ./bin/bgprobe status; ./bin/bgprobe events 10
echo "== dosectl report"; cat $D/dosectl.report 2>/dev/null
slog2info | grep -E "direct pump write|refused|denied" | tail -4
kill $PD $PC $PG $PP 2>/dev/null; sleep 0.3
