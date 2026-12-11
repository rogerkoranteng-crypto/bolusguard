#!/bin/bash
# Copy a fresh build onto a running guest without rebuilding the image (development only; the image
# from make_secure_image_host.sh already carries everything). Replaces /data/bg/bin, tools, scenarios.
#   BG_VM_PORT=<port> BG_KEY=<private key> bash tools/stage_qnx_host.sh
set -euo pipefail
source "$(dirname "$0")/vm_env.sh"
B=${BG_BUILD:-$BG_REPO/out/nto-x86_64}
cd "$BG_REPO"
bg_root "sh /data/bg/tools/stack_stop_qnx.sh 2>/dev/null; mkdir -p /data/bg/bin /data/bg/tools /data/bg/scenarios"
scp -q -P "$BG_VM_PORT" $BG_SSH_OPTS $B/{pumpd,bolusguard,cgmfeed,dosectl,bgwatch,bgprobe,bg-e2e,dosectl-test,bg-sim,bg-fuzz,bgload,bgbeatattack} root@127.0.0.1:/data/bg/bin/
scp -q -P "$BG_VM_PORT" $BG_SSH_OPTS tools/*_qnx.sh root@127.0.0.1:/data/bg/tools/
scp -q -P "$BG_VM_PORT" $BG_SSH_OPTS scenarios/*.scn root@127.0.0.1:/data/bg/scenarios/
scp -q -P "$BG_VM_PORT" $BG_SSH_OPTS system/slm/*.xml root@127.0.0.1:/data/bg/system/slm/
bg_root "chown -R 0:0 /data/bg/bin /data/bg/tools /data/bg/scenarios /data/bg/system; chmod 555 /data/bg/bin/*; chmod 444 /data/bg/tools/* /data/bg/scenarios/* /data/bg/system/slm/*; ls /data/bg/bin"
