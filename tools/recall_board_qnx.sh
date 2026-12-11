#!/bin/sh
# The recall board, on the target (root shell, secure image). Every scenario whose `recall` line names an
# FDA recall number runs once with the real typed processes; bg-e2e --board yes prints which commands the
# faulty controller got wrong and the verdict bolusguard gave each one. This script lines the rows up,
# then totals the pump-screen counts (--screen yes) of the same runs.
#   [BIN=/data/bg/bin] sh /data/bg/tools/recall_board_qnx.sh [board-file]
# BIN=<dir holding bolusguard-ablated as bolusguard> replays the board against the never-shipped ablation.
cd /data/bg || exit 2
B=${1:-/tmp/recall-board.txt}
: > "$B"; : > "$B.screens"
c() { printf '\033[2m# %s\033[0m\n' "$*"; }
sh tools/stack_stop_qnx.sh > /dev/null
for f in scenarios/*.scn; do
  grep -q '^recall .*Z-[0-9][0-9][0-9][0-9]-[0-9][0-9]' "$f" || continue
  c "${f#scenarios/}"
  on -T bg_harness_t bin/bg-e2e --bin ${BIN:-/data/bg/bin} --data data --users yes --typed --timeout-s 80 --board yes --screen yes "$f" > /tmp/rb.out 2>&1
  rc=$?
  grep '^board ' /tmp/rb.out | sed "s/\$/ rc=$rc/" >> "$B"
  grep 'pump screen:' /tmp/rb.out >> "$B.screens"
  grep -E 'final mode .* -> (PASS|FAIL)' /tmp/rb.out
done
echo
echo "RECALL       REPLAY  WRONG REFUSED THROUGH  21 CFR 880.5730"
awk '{
  verd = $0; sub(/^[^|]*\| ?/, "", verd); sub(/ rc=[0-9]+$/, "", verd)
  sc = substr($3, 1, 3); cl = $10; if ($11 == "same-class") cl = cl " same class"
  printf "%-12s %-6s %5s %7s %7s  %s\n", $2, sc, $5, $7, $9, cl
  printf "             %s\n", verd
  w += $5; r += $7; t += $9; n++; if (!seen[$2]++) u++
  if ($NF != "rc=0") bad++
} END {
  printf "\n%d replays of %d FDA recalls: %d wrong commands, %d refused, %d let through; %d runs failed\n", n, u, w, r, t, bad + 0
}' "$B"
awk '{ gsub(/[;,]/, ""); r += $4; rn += $9; a += $11; an += $16 }
  END { printf "pump screens in those runs: %d refusals, %d with a next step; %d alarms, %d with a next step\n", r, rn, a, an }' "$B.screens"
