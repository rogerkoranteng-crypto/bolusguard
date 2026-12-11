#!/bin/sh
# SIGKILL the supervisor itself; slm restarts it and the new instance says so.
B=$(pidin -F "%a %N" | awk '$2=="bolusguard"{print $1}' | head -1)
echo "$(date +%T.%N | cut -c1-12)  SIGKILL bolusguard pid $B"
on -T bg_harness_t /bin/sh -c "kill -9 $B"
i=0
while [ $i -lt 100 ]; do sleep 0.1; i=$((i+1)); N=$(pidin -F "%a %N" | awk '$2=="bolusguard"{print $1}' | head -1); [ -n "$N" ] && [ "$N" != "$B" ] && break; N=""; done
echo "$(date +%T.%N | cut -c1-12)  slm restarted bolusguard: pid ${N:-NONE} (~$((i*100)) ms)"
sleep 1; /data/bg/bin/bgprobe events 64 | tail -3
