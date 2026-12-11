#!/bin/bash
# Ablation: what slm and pumpd's dead-man stop add when bolusguard is SIGKILLed (secure image, test kit
# in /data/bg/ab). bg-qnxab kills bolusguard and reads /dev/pump0 every 2 ms for 10 s, three ways:
#   A. product stack under slm (system/slm/bolusguard.xml), dead-man 1000 ms
#   B. the same components started by hand (no slm), dead-man 1000 ms
#   C. as B, with the dead-man pushed out to an hour (--deadman-ms 3600000)
#   BG_VM_PORT=<port> BG_KEY=<key> bash tools/ab_supervision_host.sh > results/qemu/first/supervisor-kill.log
set -uo pipefail
source "$(dirname "$0")/vm_env.sh"
AB=/data/bg/ab
B=/data/bg/bin
P=/data/bg/data/profiles/1001_0_20210730.prof
R=/data/bg/data/replay/1001_0_20210730.csv
T0="--t0-file /data/bg/run/bg-t0"
pid_of() { echo "pidin -F '%a %N' | awk '\$2==\"$1\"{print \$1}' | head -1"; }
wait_basal() {  # until bolusguard holds the pump and the controller's basal is running
  bg_root "i=0; while [ \$i -lt 120 ]; do grep -q 'bolusguard attached' /dev/pump0 && ! grep -q '^basal      0.00' /dev/pump0 && break; sleep 0.5; i=\$((i+1)); done; head -2 /dev/pump0"
}
manual_stack() {  # $1 = pumpd dead-man ms
  bg_root "on -d -T pumpd_t -p 55f $B/pumpd --prio 55 --deadman-ms $1 $T0 --user 2101:2101 --pump-owner 2101:2100 >/dev/null 2>&1
    i=0; while [ ! -e /dev/pump0 ] && [ \$i -lt 50 ]; do sleep 0.1; i=\$((i+1)); done
    on -d -T bolusguard_t -p 50f $B/bolusguard --policy $P $T0 --prio 50 --user 2102:2100 >/dev/null 2>&1
    i=0; while [ ! -e /dev/name/local/bolusguard ] && [ \$i -lt 50 ]; do sleep 0.1; i=\$((i+1)); done
    on -d -T cgmfeed_t -p 40f $B/cgmfeed --recording $R $T0 --prio 40 --user 2103:2103 >/dev/null 2>&1
    on -d -T dosectl_t -p 30f $B/dosectl --recording $R --profile $P $T0 --user 2104:2104 >/dev/null 2>&1"
}
kill_run() {
  bg_root "pidin -F '%a %N' | grep -E ' (slm|pumpd|bolusguard|cgmfeed|dosectl|bgwatch)\$'"
  bg_root "g=\$($(pid_of bolusguard)); on -T bg_harness_t $AB/bg-qnxab pump-kill --pid \$g --ms 10000"
}
bg_root "uname -a; pidin -p 1 arg | tail -1"

echo "== A. product stack under slm, dead-man 1000 ms"
bg_root "sh /data/bg/tools/stack_stop_qnx.sh; on -T slm_t $B/slm -R 600/min /data/bg/system/slm/bolusguard.xml </dev/null >/data/bg/log/slm.out 2>&1 & sleep 2"
wait_basal; kill_run

echo "== B. same components, no slm, dead-man 1000 ms"
bg_root "sh /data/bg/tools/stack_stop_qnx.sh"; manual_stack 1000; wait_basal; kill_run

echo "== C. same components, no slm, dead-man 3600000 ms"
bg_root "sh /data/bg/tools/stack_stop_qnx.sh"; manual_stack 3600000; wait_basal; kill_run
bg_root "sh /data/bg/tools/stack_stop_qnx.sh"
