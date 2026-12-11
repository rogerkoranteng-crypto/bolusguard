#!/bin/sh
# ON THE QNX TARGET as root, inside the test type:  on -T bg_harness_t /bin/sh tools/attack_unpriv_qnx.sh
# Runs S18 (24 h clean day, ~30 s wall) with all four components typed and non-root, and takes
# pidin snapshots at priority 63 while an ordinary user (a real qnxuser ssh login, started from the
# host) runs a 4-thread SCHED_FIFO 20 spinner.
cd /data/bg; T=/data/bg/log/attack-e2e.txt
bin/bg-e2e --bin /data/bg/bin --data data --users yes --typed --timeout-s 80 scenarios/S18-clean-day.scn > $T 2>&1 &
E=$!
for t in 6 10 14; do
  sleep 4
  echo "== pidin at prio 63, t~${t}s ($(date))"
  on -p 63 pidin -f anpJhl | grep -E "bgload|pumpd|bolusguard|cgmfeed|dosectl|pid " 
done
wait $E; echo "bg-e2e rc=$?"
cat $T
slog2info | grep -E "stall|dead-man|Pump stopped|SILENT|DEADMAN" | tail -8
