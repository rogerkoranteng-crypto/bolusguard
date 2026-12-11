#!/bin/bash
# Ablation: what the kernel's disconnect pulse adds (secure image, test kit in /data/bg/ab).
# pumpd, bolusguard, cgmfeed and the controller started by hand (no slm, no bgwatch, so nothing restarts
# or replaces the controller). bg-qnxab SIGKILLs the controller and asks bolusguard every 1 ms until it
# raises CONTROLLER_LOST. N kills (default 5) with the shipped bolusguard, then with the test-only
# bolusguard-nopulse (the same source; _PULSE_CODE_DISCONNECT ignored, so only the 1,500 ms heartbeat
# deadline is left).
#   BG_VM_PORT=<port> BG_KEY=<key> [N=5] bash tools/ab_pulse_host.sh > results/qemu/first/death-pulse.log
set -uo pipefail
source "$(dirname "$0")/vm_env.sh"
N=${N:-5}
AB=/data/bg/ab
P=/data/bg/data/profiles/1001_0_20210730.prof
R=/data/bg/data/replay/1001_0_20210730.csv
T0="--t0-file /data/bg/run/bg-t0"
stop_all() {
  bg_root "sh /data/bg/tools/stack_stop_qnx.sh >/dev/null
    k=\$(pidin -F '%a %N' | awk '\$2 ~ /^(bolusguard|pumpd|dosectl|cgmfeed|bg-qnxab)/{print \$1}' | tr '\n' ' ')
    [ -n \"\$k\" ] && on -T bg_harness_t /bin/sh -c \"kill -9 \$k\"
    i=0; while { [ -e /dev/name/local/bolusguard ] || [ -e /dev/pump0 ]; } && [ \$i -lt 50 ]; do sleep 0.1; i=\$((i+1)); done"
}
bg_root "uname -a; pidin -p 1 arg | tail -1"
for G in bolusguard bolusguard-nopulse; do
  echo "== $G"
  stop_all
  bg_root "on -d -T pumpd_t -p 55f $AB/pumpd --prio 55 --deadman-ms 1000 $T0 --user 2101:2101 --pump-owner 2101:2100 >/dev/null 2>&1
    i=0; while [ ! -e /dev/pump0 ] && [ \$i -lt 50 ]; do sleep 0.1; i=\$((i+1)); done
    on -d -T bolusguard_t -p 50f $AB/$G --policy $P $T0 --prio 50 --user 2102:2100 >/dev/null 2>&1
    i=0; while [ ! -e /dev/name/local/bolusguard ] && [ \$i -lt 50 ]; do sleep 0.1; i=\$((i+1)); done
    on -d -T cgmfeed_t -p 40f /data/bg/bin/cgmfeed --recording $R $T0 --prio 40 --user 2103:2103 >/dev/null 2>&1"
  for k in $(seq 1 "$N"); do
    bg_root "on -d -T dosectl_t -p 30f /data/bg/bin/dosectl --recording $R --profile $P $T0 --user 2104:2104 >/dev/null 2>&1
      i=0; while [ \$i -lt 40 ]; do /data/bg/bin/bgprobe status | grep -q 'alarms 0x0\$' && break; /data/bg/bin/bgprobe status | grep -q 'alarms 0\$' && break; sleep 0.25; i=\$((i+1)); done
      c=\$(pidin -F '%a %N' | awk '\$2==\"dosectl\"{print \$1}' | head -1)
      on -T bg_harness_t $AB/bg-qnxab ctl-kill --pid \$c --ms 5000"
  done
done
stop_all
