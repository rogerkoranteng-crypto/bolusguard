#!/bin/sh
# Swap the boot stack for the 600x replay demo (system/slm/bolusguard-replay.xml). Root shell.
sh /data/bg/tools/stack_stop_qnx.sh
rm -f /data/bg/run/bg-t0 /data/bg/log/slm.out
on -T slm_t /data/bg/bin/slm -R 600/min /data/bg/system/slm/bolusguard-replay.xml < /dev/null > /data/bg/log/slm.out 2>&1 &
sleep 5
echo "replay stack started: $(date +%T)"
