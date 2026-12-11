#!/bin/bash
# Repeat the supervision demo N times on one boot and count what matters: did slm bring bolusguard
# back, did bgwatch replace all three frozen controllers, was CRASH_LOOP raised, and did pumpd's
# dead-man ever stop the pump (it must not: bolusguard keeps refreshing it through the login storm).
#   BG_VM_PORT=<port> BG_KEY=<private key> OUT=<log dir> [N=10] bash tools/storm_repeat_host.sh
set -uo pipefail
D=$(dirname "$0")
OUT=${OUT:?set OUT to a log directory}; N=${N:-10}; mkdir -p "$OUT"
bad=0
for i in $(seq 1 "$N"); do
  f="$OUT/storm-$i.log"
  OUT="$f" bash "$D/demo_supervise_host.sh"
  sup=$(grep -c "slm restarted bolusguard: pid [0-9]" "$f")
  kills=$(grep -c "bgwatch killed it; slm started dosectl pid [0-9]" "$f")
  loop=$(grep -c "ALARM *CRASH_LOOP" "$f")
  dead=$(grep -c "DEADMAN" "$f")
  line="run $i: supervisor restarted $sup/1, frozen controllers replaced $kills/3, CRASH_LOOP $loop, PUMP_DEADMAN $dead"
  echo "$line" | tee -a "$OUT/storm-tally.txt"
  [ "$sup" -eq 1 ] && [ "$kills" -eq 3 ] && [ "$loop" -ge 1 ] && [ "$dead" -eq 0 ] || bad=$((bad+1))
done
echo "$((N-bad))/$N clean runs ($(date -u))" | tee -a "$OUT/storm-tally.txt"
[ "$bad" -eq 0 ]
