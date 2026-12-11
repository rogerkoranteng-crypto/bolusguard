#!/bin/sh
# Archived: produced the logs under results/qemu/ for the image of its day (HAM, older policy names).
# Kept so those logs can be traced; the current image is driven by tools/demo_all_host.sh.
# r15, ON THE SECURE -P 21 IMAGE as root (from r14). slm starts pumpd/bolusguard/cgmfeed/dosectl typed and
# non-root plus bgwatch (bgwatch_t, uid 2105), S18 at 600x on a shared clock. No /tmp run dir any more:
# dosectl's only state dir is /data/bg/run/dosectl (uid 2104, 0700) inside /data/bg/run (uid 2101, 0755).
# The host driver (tools/r15_host.sh) has a qnxuser login plant crash-loop files and symlinks first.
# hung 1: dosectl SIGSTOPped, root shell tries fake beats. hung 2/3: inside the qnxuser 4 x FIFO 19 storm.
# The 3 hung kills are 3 real controller deaths in < 60 s: CRASH_LOOP must be raised, later boluses vetoed,
# and the operator ack at the end must clear it.
export LD_LIBRARY_PATH=/data/bg/lib
dpid() { pidin -F "%a %N %J" | awk '$2=="dosectl" && $3!="STOPPED" && $3!="DEAD"{print $1}' | head -1; }
hung() {  # $1 label, $2 fake (yes/no), $3 stage2
  P=$(dpid)
  echo "== $1: SIGSTOP dosectl $P at $(date +%T)"
  if [ "${3:-}" = stage2 ]; then kill -STOP $P; else on -T bg_harness_t /bin/sh -c "kill -STOP $P"; fi
  if [ "$2" = yes ]; then /data/bg/bin/bgbeatattack send bg-watch 30 $P; fi
  i=0; N=""
  while [ $i -lt 100 ]; do sleep 0.1; i=$((i+1)); N=$(dpid); [ -n "$N" ] && [ "$N" != "$P" ] && break; N=""; done
  echo "   $1: new dosectl pid ${N:-NONE} after ~$((i*100)) ms at $(date +%T); old pid $P state: $(pidin -p $P -F '%J' 2>/dev/null | tail -1)"
}
if [ "${1:-}" != stage2 ]; then
# Refuse to start a second copy: two slm instances put two component sets side by side.
BG_UP=$(pidin -F "%a %N" | awk '$2=="slm"||$2=="pumpd"||$2=="bolusguard"||$2=="cgmfeed"||$2=="dosectl"||$2=="bgwatch"{printf "%s(%s) ", $2, $1}')
if [ -n "$BG_UP" ]; then
  echo "refusing to start: bolusguard's slm or a component is already running: $BG_UP" >&2
  echo "stop it first (slay slm, then pumpd bolusguard cgmfeed dosectl bgwatch)" >&2
  exit 3
fi
echo "== host uptime n/a; target $(date), $(uptime 2>/dev/null)"
echo "== attacker-planted files before slm start:"
ls -ld /tmp /tmp/bgslm /dev/shmem/bolusguard 2>&1
ls -l /tmp/bgslm/ /dev/shmem/bolusguard/ /tmp/dosectl.crashloop 2>&1
echo "   /tmp/bgslm/dosectl.crashloop = $(cat /tmp/bgslm/dosectl.crashloop 2>&1)"
mkdir -p /data/bg/log; chown 0:0 /data/bg/log; chmod 700 /data/bg/log; rm -f /data/bg/log/slm.out
echo "== group/world-writable entries under /data/bg (expect none):"; ls -laR /data/bg 2>/dev/null | awk '$1 ~ /^[dl-].......w/ || $1 ~ /^[dl-]....w/'
rm -f /data/bg/run/bg-t0; mkdir -p /data/bg/run; chown 2101:2101 /data/bg/run; chmod 755 /data/bg/run
mkdir -p /data/bg/run/dosectl; chown 2104:2104 /data/bg/run/dosectl; chmod 700 /data/bg/run/dosectl
ls -la /data/bg/run /data/bg/run/dosectl
on -T slm_t /data/bg/bin/slm -R 600/min /data/bg/system/slm/bolusguard-slm-qemu-secure.xml < /dev/null > /data/bg/log/slm.out 2>&1 &
sleep 6
pidin -F "%a %U %N %P" | grep -E "slm|pumpd|bolusguard|cgmfeed|dosectl|bgwatch" | grep -v grep
echo "== 6 s after slm start: dosectl SIGABRT so far: $(grep -c 'signal 6' /data/bg/log/slm.out)"; /data/bg/bin/bgprobe status
hung "hung 1 (root sends fake beats)" yes
exec on -T bg_harness_t -p 25 sh "$0" stage2
fi
echo "== stage2 as $(id -u) prio: $(pidin -p $$ -F '%a %p' | tail -1), $(date +%T)"
sleep 12
hung "hung 2 (during qnxuser storm)" no stage2
sleep 6
hung "hung 3 (during qnxuser storm)" no stage2
sleep 40
pidin -F "%a %U %N %J" | grep -E "pumpd|bolusguard|cgmfeed|dosectl|bgwatch" | grep -v grep
sleep 60
echo "== after S18 (therapy clock), $(date +%T)"
/data/bg/bin/bgprobe status
/data/bg/bin/bgprobe events 400 > /data/bg/r15-events.txt 2>&1
echo "events: $(wc -l < /data/bg/r15-events.txt) lines"
tail -70 /data/bg/r15-events.txt
echo "== operator ack (root shell), $(date +%T)"; /data/bg/bin/bgprobe ack; sleep 1
echo "== status after ack"; /data/bg/bin/bgprobe status
echo "== slm/bgwatch output"; cat /data/bg/log/slm.out
echo "== slm 'signal 6' (SIGABRT) lines: $(grep -c 'signal 6' /data/bg/log/slm.out); 'signal 9' lines: $(grep -c 'signal 9' /data/bg/log/slm.out)"
echo "== state dir after run"; ls -la /data/bg/run/dosectl
echo "== slog2 crash-loop / state lines"; slog2info 2>/dev/null | grep -E "crash-loop|state dir|state file" | tail -10
