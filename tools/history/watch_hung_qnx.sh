#!/bin/sh
# Archived: produced the logs under results/qemu/ for the image of its day (HAM, older policy names).
# Kept so those logs can be traced; the current image is driven by tools/demo_all_host.sh.
# ON THE SECURE -P 21 IMAGE as root, right after a fresh boot. HAM (bg_ham_t), slm (slm_t) and
# bgwatch (bg_ham_t, MODE = "--ham" for the HAM-broker variant or "" for the kill fallback).
# Three rounds: SIGSTOP dosectl -> killed? -> slm restart (new pid) with timings; then SIGKILL
# bolusguard -> slm restart. HAM_ON / BW_ON override the "on -T bg_ham_t" launch prefix.
# -> SUPERVISOR_RESTARTED.   sh watch_hung_qnx.sh [--ham --period-ms 1000]
MODE="$*"
export LD_LIBRARY_PATH=/data/bg/lib; mkdir -p /data/bg/log; chmod 700 /data/bg/log; mkdir -p /data/bg/run/dosectl-dev; chown 0:0 /data/bg/run/dosectl-dev; chmod 700 /data/bg/run/dosectl-dev
${HAM_ON:-on -T bg_ham_t} /data/bg/bin/ham -vvv -f /tmp/ham.log < /dev/null > /tmp/ham.out 2>&1 &
sleep 1
on -T slm_t /data/bg/bin/slm -R 600/min /data/bg/slm-secure.xml < /dev/null > /data/bg/log/slm.out 2>&1 &
sleep 5
${BW_ON:-on -T bg_ham_t} /data/bg/bin/bgwatch $MODE < /dev/null > /tmp/bgwatch.out 2>&1 &
sleep 2
pidin -F "%a %U %N %P" | grep -E "ham|slm|pumpd|bolusguard|cgmfeed|dosectl|bgwatch" | grep -v grep
dpid() { pidin -F "%a %N %J" | awk '$2=="dosectl" && $3!="STOPPED" && $3!="DEAD"{print $1}' | head -1; }
for r in 1 2 3; do
  P=$(dpid); T0=$(date +%s)
  echo "== round $r: SIGSTOP dosectl $P at $(date +%T)"
  on -T bg_harness_t /bin/sh -c "kill -STOP $P"
  i=0; N=""
  while [ $i -lt 100 ]; do sleep 0.1; i=$((i+1)); N=$(dpid); [ -n "$N" ] && [ "$N" != "$P" ] && break; N=""; done
  echo "   round $r: new dosectl pid ${N:-NONE} after ~$((i*100)) ms (poll 100 ms); old pid state: $(pidin -p $P -F '%J' 2>/dev/null | tail -1)"
  sleep 3
done
echo "== bgwatch log"; cat /tmp/bgwatch.out
echo "== ham -vvv log (tail)"; tail -25 /tmp/ham.log
echo "== slm/ham slog"; slog2info | grep -iE "slm|ham|bgwatch|CONTROLLER" | tail -12
B=$(pidin -F "%a %N" | awk '$2=="bolusguard"{print $1}' | head -1)
echo "== SIGKILL bolusguard $B"; on -T bg_harness_t /bin/sh -c "kill -9 $B"; sleep 4
pidin -F "%a %U %N" | awk '$3=="bolusguard"'
/data/bg/bin/bgprobe events 16 2>&1 | grep -E "SUPERVISOR_RESTARTED"
