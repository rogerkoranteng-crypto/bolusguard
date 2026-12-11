#!/bin/sh
# Archived: produced the logs under results/qemu/ for the image of its day (HAM, older policy names).
# Kept so those logs can be traced; the current image is driven by tools/demo_all_host.sh.
# ON THE SECURE -P 21 IMAGE as root. HAM runs as bg_ham_t, slm as slm_t, components typed and non-root
# (system/slm/bolusguard-slm-qemu-secure.xml at /data/bg/slm-secure.xml). Then: SIGSTOP dosectl
# (hung) -> HAM must kill it, slm restart it; then SIGKILL bolusguard -> slm restarts it and the new
# instance raises SUPERVISOR_RESTARTED.
export LD_LIBRARY_PATH=/data/bg/lib; mkdir -p /data/bg/log; chmod 700 /data/bg/log; mkdir -p /data/bg/run/dosectl-dev; chown 0:0 /data/bg/run/dosectl-dev; chmod 700 /data/bg/run/dosectl-dev
on -T bg_ham_t /data/bg/bin/ham < /dev/null > /tmp/ham.out 2>&1 & HAM=$!
sleep 1; ls -d /proc/ham || echo "NO /proc/ham"
on -T slm_t /data/bg/bin/slm -R 600/min /data/bg/slm-secure.xml < /dev/null > /data/bg/log/slm.out 2>&1 & SLM=$!
sleep 5
echo "== running (pid uid type name)"; pidin -F "%a %U %N" | grep -E "ham|slm|pumpd|bolusguard|cgmfeed|dosectl" | grep -v grep
pidin -F "%a %U %N" | grep -E "ham|slm" >/dev/null
P=$(pidin -F "%a %N" | awk '$2=="dosectl"{print $1}' | head -1)
echo "== SIGSTOP dosectl $P (hung) at $(date)"; on -T bg_harness_t /bin/sh -c "kill -STOP $P"
sleep 7
echo "== after 7 s ($(date))"; pidin -F "%a %U %N %J" | awk '$3=="dosectl"'
slog2info | grep -iE "ham|CONTROLLER" | tail -6
B=$(pidin -F "%a %N" | awk '$2=="bolusguard"{print $1}' | head -1)
echo "== SIGKILL bolusguard $B at $(date)"; on -T bg_harness_t /bin/sh -c "kill -9 $B"
sleep 4
echo "== after 4 s"; pidin -F "%a %U %N" | awk '$3=="bolusguard"'
/data/bg/bin/bgprobe status 2>&1; /data/bg/bin/bgprobe events 16 2>&1 | grep -E "SUPERVISOR_RESTARTED|CONTROLLER|ALARM" ; true
echo "== HAM entities"; ls /proc/ham
echo "== cleanup"; for n in slm ham pumpd bolusguard cgmfeed dosectl; do for p in $(pidin -F "%a %N" | awk -v n=$n '$2==n{print $1}'); do on -T bg_harness_t /bin/sh -c "kill -9 $p"; done; done
