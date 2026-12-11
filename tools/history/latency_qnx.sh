#!/bin/sh
# Archived: produced the logs under results/qemu/ for the image of its day (HAM, older policy names).
# Kept so those logs can be traced; the current image is driven by tools/demo_all_host.sh.
# ON THE QNX TARGET (as root). Command-to-verdict latency with kernel trace evidence.
# TODO(sdk): written against the QNX 8.0 docs, not yet run.
#   tracelogger: https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/t/tracelogger.html
# bolusguard emits user events 100 (command received, a=seq) and 101 (verdict, a=seq) with
# TraceEvent(); the gap between them for the same seq is the in-supervisor latency, and the
# kernel events around them show who held the CPU.
#
# Priorities: pumpd 55, bolusguard 50, load 30.
#   Phase 1 idle, controller at 40.
#   Phase 2 load at 30, controller at 40 (above the load): commands still go through, and the
#           numbers show bolusguard's own handling time with the CPUs saturated below it.
#   Phase 3 load at 30, controller at 10 (below the load): the controller is starved. This phase
#           does not measure latency; it shows the heartbeat deadline pulse (priority 50) firing on
#           time and bolusguard entering HOLDOVER while the controller cannot run.
set -eu
BIN=${BIN:-/usr/bin}
PROF=${PROF:-/etc/bolusguard/bench.prof}     # system/bench.prof in the repo
"$BIN/pumpd" --prio 55 & PP=$!
sleep 0.5
"$BIN/bolusguard" --policy "$PROF" --prio 50 & PG=$!
sleep 0.5

tracelogger -n 0 -s 10 -f /tmp/idle.kev & TL=$!
on -p 40 "$BIN/dosectl" --bench 20000 --gap-us 200 > /tmp/idle.json
wait $TL || true

on -p 30 "$BIN/bgload" --threads 4 --prio 30 --seconds 40 & PL=$!
tracelogger -n 0 -s 10 -f /tmp/load.kev & TL=$!
on -p 40 "$BIN/dosectl" --bench 20000 --gap-us 200 > /tmp/load.json
wait $TL || true

# Phase 3: starved controller. bench.prof relaxes the heartbeat deadline to 60 s; to watch the
# holdover begin, run this phase with PROF=/etc/bolusguard/patient.prof (1.5 s deadline).
tracelogger -n 0 -s 10 -f /tmp/starved.kev & TL=$!
on -p 10 "$BIN/dosectl" --bench 2000 --gap-us 1000 > /tmp/starved.json || true
wait $TL || true
kill $PL $PG $PP 2>/dev/null || true
cat /tmp/idle.json /tmp/load.json
slog2info -b bolusguard | tail -20
# Then: traceprinter -f /tmp/load.kev | grep -E 'USREVENT.*(100|101)' > /tmp/load-events.txt
