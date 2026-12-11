#!/bin/bash
# Archived: produced the logs under results/qemu/ for the image of its day (HAM, older policy names).
# Kept so those logs can be traced; the current image is driven by tools/demo_all_host.sh.
# r7: one boot, all scenarios; bg-e2e runs in the test type bg_harness_t, which may signal the typed children
L=${L:-$(cd "$(dirname "$0")/.." && pwd)/results/qemu/r7/e2e-all-harness-type.log}
cd "${BG_VM_DIR:?set BG_VM_DIR}"
O="-i ${BG_KEY:?set BG_KEY} -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR -o ConnectTimeout=3"
echo "== on -T bg_harness_t bg-e2e --users yes --typed, secure -P 21 IFS (ifs-r7.bin), single boot, $(date -u)" > $L
for sc in "$@"; do
  echo "=== $sc" >> $L
  timeout 100 ssh -p ${BG_VM_PORT:-8022} $O root@127.0.0.1 "cd /data/bg; export LD_LIBRARY_PATH=/data/bg/lib; /proc/boot/on -T bg_harness_t bin/bg-e2e --bin /data/bg/bin --data data --users yes --typed --timeout-s 80 scenarios/$sc; echo rc=\$?; pidin -f an | grep -E 'pumpd|bolusguard|cgmfeed|dosectl' | grep -v grep | sed 's/^/leftover: /'" >> $L 2>&1
done
echo "== done $(date -u)" >> $L
