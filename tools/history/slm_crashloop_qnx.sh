#!/bin/sh
# Archived: produced the logs under results/qemu/ for the image of its day (HAM, older policy names).
# Kept so those logs can be traced; the current image is driven by tools/demo_all_host.sh.
# ON THE QNX TARGET as root. Starts the system under slm with the given -R limit, then kills
# bolusguard N times, 1 s apart (a crash loop), and reports whether slm still restarted it.
# usage: slm_crashloop_qnx.sh <R e.g. 600/min | default> <kills>
R=$1; N=$2; export LD_LIBRARY_PATH=/data/bg/lib
mkdir -p /data/bg/run/dosectl-dev; chown 0:0 /data/bg/run/dosectl-dev; chmod 700 /data/bg/run/dosectl-dev
if [ "$R" = default ]; then /data/bg/bin/slm /data/bg/slm-qemu.xml & else /data/bg/bin/slm -R "$R" /data/bg/slm-qemu.xml & fi
SLM=$!
sleep 4
echo "== slm -R $R: running before"; pidin -F "%a %b %N" | grep -E "pumpd|bolusguard|cgmfeed|dosectl" | grep -v grep
i=0; while [ $i -lt $N ]; do
  P=$(pidin -F "%a %N" | awk '$2=="bolusguard"' | awk '{print $1}' | head -1)
  if [ -z "$P" ]; then echo "kill $i: bolusguard NOT running (slm gave up)"; else slay -9 -f $P >/dev/null 2>&1 || kill -9 $P; echo "kill $i: pid $P"; fi
  i=$((i+1)); sleep 1
done
sleep 3
echo "== after $N kills"; pidin -F "%a %N" | grep -E "bolusguard|pumpd" | grep -v grep || echo "bolusguard not running"
LD_LIBRARY_PATH=/data/bg/lib /data/bg/bin/bgprobe status 2>&1; LD_LIBRARY_PATH=/data/bg/lib /data/bg/bin/bgprobe events 16 2>&1; cat /dev/pump0 2>&1 | grep -E "motor|dead-man"
slog2info -b slm 2>/dev/null | tail -4
kill $SLM; sleep 1; slay -f pumpd bolusguard cgmfeed dosectl >/dev/null 2>&1
