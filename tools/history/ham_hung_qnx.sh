#!/bin/sh
# Archived: produced the logs under results/qemu/ for the image of its day (HAM, older policy names).
# Kept so those logs can be traced; the current image is driven by tools/demo_all_host.sh.
# ON THE QNX TARGET as root. HAM kill of a hung controller: ham runs, slm (-R 600/min) starts the
# system with dosectl beating to HAM every 1 s. dosectl is frozen with SIGSTOP (hung, still
# alive); HAM should kill it after the missed beats, slm restart it, bolusguard alarm meanwhile.
export LD_LIBRARY_PATH=/data/bg/lib; mkdir -p /data/bg/run/dosectl-dev; chown 0:0 /data/bg/run/dosectl-dev; chmod 700 /data/bg/run/dosectl-dev
/data/bg/bin/ham & HAM=$!
sleep 1; ls -d /proc/ham
/data/bg/bin/slm -R 600/min /data/bg/slm-qemu-ham.xml & SLM=$!
sleep 4
P=$(pidin -F "%a %N" | awk '$2=="dosectl"{print $1}' | head -1)
echo "== dosectl pid $P; slog:"; slog2info | grep "HAM heartbeat" | tail -1
echo "== SIGSTOP dosectl $P (hung)"; date; kill -STOP $P
sleep 7; date
echo "== after 7 s"; pidin -F "%a %N %J" | awk '$2=="dosectl"'
/data/bg/bin/bgprobe status; /data/bg/bin/bgprobe events 8
slog2info | grep -E "dosectl|CONTROLLER|HAM" | grep -v "unreachable" | tail -6
kill $SLM; sleep 1; slay -f pumpd bolusguard cgmfeed dosectl >/dev/null 2>&1; kill $HAM
