#!/bin/sh
# Hang the dose controller N times (SIGSTOP from the test type) and print how fast bgwatch + slm replace it.
#   sh demo_hang_qnx.sh <label> [wait_s_before]
dpid() { pidin -F "%a %N %J" | awk '$2=="dosectl" && $3!="STOPPED" && $3!="DEAD"{print $1}' | head -1; }
[ -n "${2:-}" ] && sleep $2
if [ "${1:-}" = storm ]; then
  echo "$(date +%T.%N | cut -c1-12)  qnxuser spinners on the CPU:"; pidin -F "%a %b %U %N %p %J" | awk '$3==1000 && $4=="bgload"'
fi
P=$(dpid)
echo "$(date +%T.%N | cut -c1-12)  SIGSTOP dosectl pid $P (controller frozen)"
if [ "${1:-}" = storm ] || [ "${1:-}" = again ]; then kill -STOP $P; else on -T bg_harness_t /bin/sh -c "kill -STOP $P"; fi
i=0; N=""
while [ $i -lt 100 ]; do sleep 0.1; i=$((i+1)); N=$(dpid); [ -n "$N" ] && [ "$N" != "$P" ] && break; N=""; done
echo "$(date +%T.%N | cut -c1-12)  bgwatch killed it; slm started dosectl pid ${N:-NONE} (~$((i*100)) ms)"
/data/bg/bin/bgprobe status
