#!/bin/sh
# Archived: produced the logs under results/qemu/ for the image of its day (HAM, older policy names).
# Kept so those logs can be traced; the current image is driven by tools/demo_all_host.sh.
# r17: does a qnxuser 4 x FIFO 19 storm make pumpd's dead-man fire? Root shell on the secure image.
#   sh r17_deadman_qnx.sh kill|nokill     (kill = SIGKILL bolusguard first, slm restarts it)
export LD_LIBRARY_PATH=/data/bg/lib
sh /data/bg/tools/demo_start_qnx.sh
case "$1" in kill*) sh /data/bg/tools/demo_killsup_qnx.sh;; esac
case "$1" in *hang) sh /data/bg/tools/demo_hang_qnx.sh;; esac
pidin -F "%a %b %N %p %J" | grep -E "pumpd|bolusguard"
echo "$(date +%T) waiting for the qnxuser storm (host starts it now)"; sleep 8
pidin -F "%a %U %N %p %J" | awk '$2==1000'
sleep 26
echo "$(date +%T) after the storm:"; /data/bg/bin/bgprobe events 64 | grep -E "DEADMAN|STOPPED|SUPERVISOR|mode" ; /data/bg/bin/bgprobe status
grep -E "deadman|dead-man|signal" /data/bg/log/slm.out | tail -5
