#!/bin/bash
# All fault scenarios on one boot of the secure image, each with real processes, typed and non-root.
# bg-e2e runs in the test type bg_harness_t, which may signal the typed children it starts.
#   BG_VM_PORT=<port> BG_KEY=<private key> L=<log> bash tools/run_scenarios_host.sh [S01-....scn ...]
# With no arguments every scenarios/*.scn runs, in order. The boot stack is stopped first.
# BG_E2E_EXTRA adds bg-e2e options, e.g. "--screen yes --board yes" for the pump screens and the recall board.
set -uo pipefail
source "$(dirname "$0")/vm_env.sh"
L=${L:?set L to the log file}
[ $# -gt 0 ] && set -- "$@" || set -- $(cd "$BG_REPO/scenarios" && ls *.scn)
bg_root "sh /data/bg/tools/stack_stop_qnx.sh" > "$L" 2>&1
echo "== bg-e2e --users yes --typed ${BG_E2E_EXTRA:-}in bg_harness_t, secure -P 21 image, one boot, $(date -u)" >> "$L"
pass=0; fail=0
for sc in "$@"; do
  echo "=== $sc" >> "$L"
  r=$(timeout 100 ssh -n -p "$BG_VM_PORT" $BG_SSH_OPTS root@127.0.0.1 "cd /data/bg; on -T bg_harness_t bin/bg-e2e --bin /data/bg/bin --data data --users yes --typed --timeout-s 80 ${BG_E2E_EXTRA:-} scenarios/$sc; echo rc=\$?; pidin -F '%N' | grep -E '^(pumpd|bolusguard|cgmfeed|dosectl)$' | sed 's/^/leftover: /'" 2>&1)
  echo "$r" >> "$L"
  if echo "$r" | grep -q '^rc=0$' && ! echo "$r" | grep -q '^leftover'; then pass=$((pass+1)); else fail=$((fail+1)); echo "FAIL $sc"; fi
done
echo "== done $(date -u): $pass passed, $fail failed" >> "$L"
echo "$pass passed, $fail failed (log: $L)"
[ $fail -eq 0 ]
