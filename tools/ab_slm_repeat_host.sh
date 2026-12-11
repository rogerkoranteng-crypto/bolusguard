#!/bin/bash
# bolusguard SIGKILLed N times (default 20) under the product slm stack; /dev/pump0 read every 2 ms for 3 s
# after each kill. Run after ab_supervision_host.sh or on a fresh boot (slm already running).
#   BG_VM_PORT=<port> BG_KEY=<key> [N=20] bash tools/ab_slm_repeat_host.sh > results/qemu/first/slm-kill-x20.log
set -uo pipefail
source "$(dirname "$0")/vm_env.sh"
N=${N:-20}
bg_root "pidin -F '%a %N' | grep -q ' slm\$' || { on -T slm_t /data/bg/bin/slm -R 600/min /data/bg/system/slm/bolusguard.xml </dev/null >/data/bg/log/slm.out 2>&1 & sleep 2; }"
bg_root "i=0; while [ \$i -lt 120 ]; do grep -q 'bolusguard attached' /dev/pump0 && ! grep -q '^basal      0.00' /dev/pump0 && break; sleep 0.5; i=\$((i+1)); done; head -2 /dev/pump0"
for k in $(seq 1 "$N"); do
  echo "== kill $k"
  bg_root "g=\$(pidin -F '%a %N' | awk '\$2==\"bolusguard\"{print \$1}' | head -1); on -T bg_harness_t /data/bg/ab/bg-qnxab pump-kill --pid \$g --ms 3000 | grep -E 'RESULT|STOPPED'"
  sleep 2
done
