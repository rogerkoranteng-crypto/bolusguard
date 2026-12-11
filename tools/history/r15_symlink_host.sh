#!/bin/bash
# Archived: produced the logs under results/qemu/ for the image of its day (HAM, older policy names).
# Kept so those logs can be traced; the current image is driven by tools/demo_all_host.sh.
# r15: qnxuser plants symlinks to /etc/passwd and the slm config at every dosectl state-file name it can reach,
# then root runs tools/r15_symlink_qnx.sh.   OUT=<dir> BG_VM_PORT=<port> bash tools/r15_symlink_host.sh
set -u; P=${BG_VM_PORT:-8022}; OUT=${OUT:?}
O="-i ${BG_KEY:?set BG_KEY} -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR -o ConnectTimeout=5"
mkdir -p "$OUT"; REPO=$(cd "$(dirname "$0")/.." && pwd)
scp -q -P $P $O "$REPO/tools/r15_symlink_qnx.sh" root@127.0.0.1:/data/bg/tools/
timeout 60 ssh -p $P $O qnxuser@127.0.0.1 'id; X=/data/bg/system/slm/bolusguard-slm-qemu-secure.xml
  mkdir -p /tmp/bgslm 2>/dev/null
  for d in /tmp/bgslm /tmp /data/bg/run /data/bg/run/dosectl /dev/shmem; do
    for n in dosectl.crashloop dosectl.report; do
      rm -f $d/$n 2>/dev/null; ln -s /etc/passwd $d/$n 2>&1; echo "ln $d/$n -> /etc/passwd rc=$?"
    done
  done
  ln -sf $X /tmp/bgslm/dosectl.report; echo "ln /tmp/bgslm/dosectl.report -> slm xml rc=$?"
  ls -l /tmp/bgslm /tmp/dosectl.crashloop /tmp/dosectl.report' > "$OUT/qnxuser-symlinks.log" 2>&1
timeout 120 ssh -p $P $O root@127.0.0.1 "sh /data/bg/tools/r15_symlink_qnx.sh" > "$OUT/root-symlink-test.log" 2>&1
