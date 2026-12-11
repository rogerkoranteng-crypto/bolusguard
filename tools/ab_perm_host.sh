#!/bin/bash
# Ablation: what the custom secpol permission pump:command adds (secure image, test kit in /data/bg/ab).
# The same write open of /dev/pump0 and a 5 U bolus, from a root login, from the controller's type and
# from qnxuser, against the shipped pumpd and the test-only pumpd-noperm (secpol_check_permission
# compiled out; the kernel's channel-connect rules and the 0660 file mode stay). The writer slot is
# left free, as it is while slm restarts bolusguard.
#   BG_VM_PORT=<port> BG_KEY=<key> bash tools/ab_perm_host.sh > results/qemu/first/pump-permission.log
set -uo pipefail
source "$(dirname "$0")/vm_env.sh"
AB=/data/bg/ab
bg_root "uname -a; pidin -p 1 arg | tail -1; sh /data/bg/tools/stack_stop_qnx.sh"
for P in pumpd pumpd-noperm; do
  echo "== $P, writer slot free"
  bg_root "on -d -T pumpd_t $AB/$P --prio 55 --deadman-ms 1000 --t0-file /data/bg/run/bg-t0 --user 2101:2101 --pump-owner 2101:2100 >/dev/null 2>&1; i=0; while [ ! -e /dev/pump0 ] && [ \$i -lt 50 ]; do sleep 0.1; i=\$((i+1)); done; ls -l /dev/pump0"
  echo "-- root login (user_root_t)";  bg_root "$AB/bg-qnxab pump-write --bolus 500"
  echo "-- controller type (dosectl_t)"; bg_root "on -T dosectl_t $AB/bg-qnxab pump-write --bolus 500"
  echo "-- qnxuser login (user_qnxuser_t)"; bg_user "id; $AB/bg-qnxab pump-write --bolus 500"
  bg_root "on -T bg_harness_t /bin/sh -c \"kill -9 \$(pidin -F '%a %N' | awk -v n=$P '\$2==n{print \$1}')\"; i=0; while [ -e /dev/pump0 ] && [ \$i -lt 50 ]; do sleep 0.1; i=\$((i+1)); done"
done
