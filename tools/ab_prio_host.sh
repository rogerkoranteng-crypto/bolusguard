#!/bin/bash
# Ablation: what _NTO_CHF_FIXED_PRIORITY on bolusguard's channel adds (secure image, test kit in /data/bg/ab).
# bolusguard (FIFO 50) and pumpd (FIFO 55) on CPU 0. A priority-10 controller on CPU 1 sends refused
# bolus commands back to back (dosectl --bench). One second in, a FIFO-20 spinner takes CPU 0 for 3 s:
# above the controller, far below bolusguard. Shipped bolusguard against the test-only bolusguard-noprio
# (the same source with priority inheritance back on: the receive thread runs at its sender's 10).
#   BG_VM_PORT=<port> BG_KEY=<key> bash tools/ab_prio_host.sh > results/qemu/first/fixed-priority.log
set -uo pipefail
source "$(dirname "$0")/vm_env.sh"
AB=/data/bg/ab
bg_root "uname -a; pidin -p 1 arg | tail -1; sh /data/bg/tools/stack_stop_qnx.sh
  printf 'heartbeat_deadline_ms = 60000\ncmd_max_age_ms = 60000\n' > /tmp/bench.prof; chmod 444 /tmp/bench.prof"
for G in bolusguard bolusguard-noprio; do
  echo "== $G"
  bg_root "on -d -C 0 -T pumpd_t $AB/pumpd --prio 55 --deadman-ms 1000 --t0-file /data/bg/run/bg-t0 >/dev/null 2>&1
    i=0; while [ ! -e /dev/pump0 ] && [ \$i -lt 50 ]; do sleep 0.1; i=\$((i+1)); done
    on -d -C 0 -T bolusguard_t $AB/$G --policy /tmp/bench.prof --t0-file /data/bg/run/bg-t0 --prio 50 >/dev/null 2>&1
    i=0; while [ ! -e /dev/name/local/bolusguard ] && [ \$i -lt 50 ]; do sleep 0.1; i=\$((i+1)); done
    on -C 1 -p 30f -T bg_harness_t $AB/bg-qnxab pump-watch --ms 7000 > /tmp/watch.out 2>&1 &
    on -C 1 -p 10f -T dosectl_t $AB/dosectl --bench 20000 --gap-us 200 > /tmp/bench.out 2>&1 &
    sleep 1
    echo '-- t=1 s: FIFO-20 spinner on CPU 0 for 3 s'
    on -C 0 -p 20f $AB/bgload --threads 1 --prio 20 --seconds 3 &
    sleep 1.5
    echo '-- during the spin (priority column):'; on -C 1 pidin -F '%a %N %b %p %J' | grep -E 'bolusguard|pumpd|dosectl|bgload'
    wait
    echo '-- /dev/pump0 read every 2 ms from CPU 1 (t=0 is 1 s before the spin):'; cat /tmp/watch.out
    echo '-- controller round trips (MsgSend to verdict, 20,000 commands):'; cat /tmp/bench.out
    echo '-- pump:'; cat /dev/pump0
    echo '-- bolusguard alarms:'; /data/bg/bin/bgprobe status
    k=\$(pidin -F '%a %N' | awk '\$2 ~ /^(bolusguard|pumpd|dosectl|bgload|bg-qnxab)/{print \$1}' | tr '\\n' ' ')
    [ -n \"\$k\" ] && on -T bg_harness_t /bin/sh -c \"kill -9 \$k\"
    i=0; while [ -e /dev/name/local/bolusguard ] || [ -e /dev/pump0 ] && [ \$i -lt 50 ]; do sleep 0.1; i=\$((i+1)); done"
done
