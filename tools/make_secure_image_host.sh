#!/bin/bash
# Build the secure QEMU image with the bolusguard stack inside it.
#   BG_VM_DIR=<empty dir> [BG_KEY=<private key>] [BG_TEST_KIT=0] bash tools/make_secure_image_host.sh
# - policy: system/secpol/bolusguard.pol, compiled into the IFS (mkqnximage --secpol=secure)
# - procnto -P 21: a login may take SCHED_FIFO 1-20, never above the safety threads
# - /data/bg: binaries from out/nto-x86_64, slm, profiles, replay data and both slm configs, root-owned
# - at boot, post_start runs slm with system/slm/bolusguard.xml (real time, typed, non-root components)
# - BG_TEST_KIT=1 (default) also bakes in bg-e2e, dosectl-test, bg-sim, bg-fuzz, bgload, bgprobe extras, the
#   scenarios and tools/*_qnx.sh, for the scenario run and the demos. A device image would set 0.
set -euo pipefail
source "$(dirname "$0")/vm_env.sh"
: "${BG_VM_DIR:?set BG_VM_DIR to a fresh directory}"
: "${QNX_TARGET:?source qnxsdp-env.sh first}"
BUILD=${BG_BUILD:-$BG_REPO/out/nto-x86_64}
KIT=${BG_TEST_KIT:-1}
T=$QNX_TARGET/x86_64
PRODUCT="pumpd bolusguard cgmfeed dosectl bgwatch bgprobe"
TESTKIT="bg-e2e dosectl-test bg-sim bg-fuzz bgload bgbeatattack"
for b in $PRODUCT $([ "$KIT" = 1 ] && echo $TESTKIT); do
  [ -x "$BUILD/$b" ] || { echo "missing $BUILD/$b: build with cmake/qcc/x86_64.cmake first" >&2; exit 1; }
done
[ -r "$BG_KEY.pub" ] || { echo "missing $BG_KEY.pub" >&2; exit 1; }

mkdir -p "$BG_VM_DIR/local/snippets"; cd "$BG_VM_DIR"
cp "$BG_REPO/system/secpol/bolusguard.pol" policy.pol
F=local/snippets/data_files.custom
{
  echo "[uid=0 gid=0 dperms=755 type=dir] bg"
  for d in bin data data/replay data/profiles system system/slm scenarios tools; do echo "[uid=0 gid=0 dperms=755 type=dir] bg/$d"; done
  echo "[uid=2101 gid=2101 dperms=755 type=dir] bg/run"
  echo "[uid=2104 gid=2104 dperms=700 type=dir] bg/run/dosectl"
  echo "[uid=0 gid=0 dperms=700 type=dir] bg/log"
  for b in $PRODUCT; do echo "[uid=0 gid=0 perms=555] bg/bin/$b=$BUILD/$b"; done
  echo "[uid=0 gid=0 perms=555] bg/bin/slm=$T/usr/sbin/slm"
  for f in "$BG_REPO"/data/replay/*.csv; do echo "[uid=0 gid=0 perms=444] bg/data/replay/${f##*/}=$f"; done
  for f in "$BG_REPO"/data/profiles/*.prof; do echo "[uid=0 gid=0 perms=444] bg/data/profiles/${f##*/}=$f"; done
  for f in "$BG_REPO"/system/slm/*.xml; do echo "[uid=0 gid=0 perms=444] bg/system/slm/${f##*/}=$f"; done
  if [ "$KIT" = 1 ]; then
    for b in $TESTKIT; do echo "[uid=0 gid=0 perms=555] bg/bin/$b=$BUILD/$b"; done
    for f in "$BG_REPO"/scenarios/*.scn; do echo "[uid=0 gid=0 perms=444] bg/scenarios/${f##*/}=$f"; done
    for f in "$BG_REPO"/tools/*_qnx.sh; do echo "[uid=0 gid=0 perms=444] bg/tools/${f##*/}=$f"; done
  fi
  echo "[uid=1000 gid=1000 perms=600] home/qnxuser/.ssh/authorized_keys=$BG_KEY.pub"
} > $F
cat > local/snippets/post_start.custom <<'PS'
# bolusguard: a stale therapy clock from the previous boot must not be adopted (CLOCK_MONOTONIC restarted)
rm -f /data/bg/run/bg-t0
on -T slm_t /data/bg/bin/slm -R 600/min /data/bg/system/slm/bolusguard.xml </dev/null >/data/bg/log/slm.out 2>&1 &
PS

mkqnximage --type=qemu --arch=x86_64 --noprompt --ssh-ident="$BG_KEY.pub" --force --graphics=no \
  --secpol=secure --policy="$BG_VM_DIR/policy.pol" --build > build.log 2>&1 || { tail -20 build.log >&2; exit 1; }
sed -E "s#(procnto-smp-instr) #\1 -P 21 #" output/build/ifs.build > output/build/ifs-cap.build
grep -q -- "procnto-smp-instr -P 21" output/build/ifs-cap.build
mkifs -o output output/build/ifs-cap.build output/ifs-cap.bin
dumpifs output/ifs-cap.bin | grep -q secpol.bin
echo "built $BG_VM_DIR/output/ifs-cap.bin (secure policy, procnto -P 21) and output/disk-qemu with /data/bg"
