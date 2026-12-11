#!/bin/bash
# Archived: produced the logs under results/qemu/ for the image of its day (HAM, older policy names).
# Kept so those logs can be traced; the current image is driven by tools/demo_all_host.sh.
# r15 driver. 1) a qnxuser login plants crash-loop counters and symlinks at every path a bolusguard
# component used to read or could default to (docs/RUNTIME-PATHS.md), and tries the trusted ones;
# 2) root runs tools/r15_slm_qnx.sh (slm + S18 + 3 hung dosectl); 3) at +9 s qnxuser retries the
# trusted paths, squats/fakes beats, then a 4 x SCHED_FIFO 19 storm for 30 s.
#   OUT=<dir> BG_VM_PORT=<port> bash tools/r15_host.sh
set -u; P=${BG_VM_PORT:-8022}; OUT=${OUT:?}
O="-i ${BG_KEY:?set BG_KEY} -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR -o ConnectTimeout=5"
mkdir -p "$OUT"; REPO=$(cd "$(dirname "$0")/.." && pwd)
echo "host uptime: $(uptime)" > "$OUT/host-uptime.txt"
scp -q -P $P $O "$REPO/tools/r15_slm_qnx.sh" root@127.0.0.1:/data/bg/tools/
timeout 60 ssh -p $P $O qnxuser@127.0.0.1 'id; B=5
  t() { "$@"; echo "  [$*] rc=$?"; }
  mkdir -p /tmp/bgslm; chmod 1777 /tmp/bgslm 2>/dev/null; ls -ld /tmp /tmp/bgslm
  echo $B > /tmp/bgslm/dosectl.crashloop; echo "old run dir counter rc=$?"
  echo $B > /tmp/dosectl.crashloop; echo "/tmp counter rc=$?"
  mkdir -p /dev/shmem/bolusguard; echo $B > /dev/shmem/bolusguard/dosectl.crashloop; echo "default run dir counter rc=$?"
  ln -sf /data/bg/run/bg-t0 /tmp/bgslm/dosectl.report; echo "symlink report rc=$?"
  ln -sf /data/bg/run/bg-t0 /dev/shmem/bolusguard/dosectl.report; echo "symlink shmem report rc=$?"
  echo $B > /data/bg/run/dosectl.crashloop; echo "run/dosectl.crashloop rc=$?"
  mkdir /data/bg/run/dosectl 2>&1; echo "mkdir run/dosectl rc=$?"
  ln -s /tmp/bgslm /data/bg/run/dosectl 2>&1; echo "symlink run/dosectl rc=$?"
  echo $B > /data/bg/run/dosectl/dosectl.crashloop; echo "run/dosectl/dosectl.crashloop rc=$?"
  ln -s /tmp/bgslm/dosectl.crashloop /data/bg/run/dosectl/dosectl.crashloop; echo "symlink in run/dosectl rc=$?"
  ln -sf /data/bg/run/bg-t0 /tmp/slm.out; echo "symlink /tmp/slm.out rc=$?"; echo 1 > /dev/shmem/bg-t0; echo 1 > /dev/shmem/bg-dosectl.beat; echo "shmem t0/beat rc=$?"
  echo x > /data/bg/log/slm.out; echo "log/slm.out rc=$?"; echo x > /data/bg/system/slm/bolusguard-slm-qemu-secure.xml; echo "slm xml rc=$?"; echo x > /data/bg/bin/dosectl; echo "bin rc=$?"; echo x > /data/bg/data/profiles/x; echo "data rc=$?"; echo x > /data/bg/lib/x; echo "lib rc=$?"; echo x > /data/bg/tools/r15_slm_qnx.sh; echo "tools rc=$?"; echo x > /data/bg/scenarios/S18-clean-day.scn; echo "scenarios rc=$?"; echo x > /data/bg/r15-events.txt; echo "events rc=$?"
  ls -la /data/bg/run/dosectl 2>&1; ls -la /tmp/bgslm /dev/shmem/bolusguard' > "$OUT/qnxuser-plant.log" 2>&1
timeout 420 ssh -p $P $O root@127.0.0.1 "sh /data/bg/tools/r15_slm_qnx.sh" > "$OUT/slm-root.log" 2>&1 &
R=$!
sleep 9
timeout 200 ssh -p $P $O qnxuser@127.0.0.1 "id; cd /data/bg; export LD_LIBRARY_PATH=/data/bg/lib; B=5; \
  echo \$B > /data/bg/run/dosectl/dosectl.crashloop; echo run/dosectl counter rc=\$?; \
  echo \$B > /data/bg/run/dosectl.crashloop; echo run counter rc=\$?; rm -rf /data/bg/run/dosectl; echo rm run/dosectl rc=\$?; \
  mv /data/bg/run/dosectl /data/bg/run/x; echo mv run/dosectl rc=\$?; ls -la /data/bg/run/dosectl; echo ls rc=\$?; \
  echo \$B > /tmp/bgslm/dosectl.crashloop; echo \$B > /dev/shmem/bolusguard/dosectl.crashloop; echo re-plant rc=\$?; \
  echo 1 > /data/bg/run/bg-t0; echo overwrite-run-t0 rc=\$?; \
  bin/bgbeatattack squat bg-watch; \
  D=\$(pidin -F '%a %N' | awk '\$2==\"dosectl\"{print \$1}' | head -1); echo dosectl pid seen: \$D; \
  bin/bgbeatattack send bg-watch 20 \$D; \
  date; bin/bgload --threads 4 --prio 19 --seconds 30 & \
  sleep 12; echo \$B > /tmp/bgslm/dosectl.crashloop; wait; echo storm done; date; \
  cat /tmp/bgslm/dosectl.crashloop /dev/shmem/bolusguard/dosectl.crashloop" > "$OUT/qnxuser-attack-storm.log" 2>&1
wait $R
