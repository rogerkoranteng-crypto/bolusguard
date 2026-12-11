#!/bin/sh
# Command-to-verdict latency of bolusguard on the LINUX HOST, idle and under CPU load.
# These are host numbers for the test stand-in (Unix sockets, no real-time scheduling). They are
# not QNX numbers; the target run is tools/history/latency_qnx_run.sh.
#   tools/latency_host.sh build eval/latency-host.json
set -eu
BIN=${1:-build}
OUT=${2:-eval/latency-host.json}
N=${N:-5000}   # eval/latency-host.json was made with N=5000
RUN=$(mktemp -d /tmp/bg-lat-XXXXXX)
cleanup() { kill $PG $PP 2>/dev/null || true; rm -f "$RUN"/pump0.sock "$RUN"/bolusguard.sock "$RUN"/*.audit.log "$RUN"/policy.prof; rmdir "$RUN" 2>/dev/null || true; }
trap cleanup EXIT
printf 'heartbeat_deadline_ms = 60000\ncmd_max_age_ms = 60000\n' > "$RUN/policy.prof"
"$BIN/pumpd" --run "$RUN" & PP=$!
sleep 0.3
"$BIN/bolusguard" --run "$RUN" --policy "$RUN/policy.prof" & PG=$!
sleep 0.3
idle=$("$BIN/dosectl" --run "$RUN" --bench "$N" --gap-us 200)
CPUS=$(nproc)
"$BIN/bgload" --threads "$CPUS" --seconds 600 & PL=$!
sleep 0.5
loaded=$("$BIN/dosectl" --run "$RUN" --bench "$N" --gap-us 200)
kill $PL 2>/dev/null || true
host=$(uname -sr)
cpu=$(grep -m1 'model name' /proc/cpuinfo | cut -d: -f2 | sed 's/^ *//')
mkdir -p "$(dirname "$OUT")"
cat > "$OUT" <<JSON
{
  "what": "dosectl MsgSend-equivalent round trip to bolusguard for a bolus it must refuse; Linux host stand-in, not QNX",
  "host": "$host",
  "cpu": "$cpu",
  "load": "bgload: $CPUS spinning threads at normal priority",
  "idle": $idle,
  "loaded": $loaded
}
JSON
cat "$OUT"
