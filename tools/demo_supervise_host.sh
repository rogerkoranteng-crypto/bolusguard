#!/bin/bash
# Run the supervision demo from the host: root runs tools/demo_supervise_qnx.sh on the guest while a real
# qnxuser login starts 4 x SCHED_FIFO 19 spinners (the highest priority a login may take) 16 s in.
#   BG_VM_PORT=<port> BG_KEY=<private key> [OUT=<log>] bash tools/demo_supervise_host.sh
set -uo pipefail
source "$(dirname "$0")/vm_env.sh"
OUT=${OUT:-/dev/stdout}
( sleep 16; bg_user "cd /data/bg; nohup bin/bgload --threads 4 --prio 19 --seconds 25 > /dev/null 2>&1 &" ) &
bg_root "cd /data/bg; sh tools/demo_supervise_qnx.sh" > "$OUT" 2>&1
wait
