#!/bin/sh
# Reproduce the saved results in eval/: real-data sweep and every scenario in the simulator.
set -eu
BIN=${1:-build}
mkdir -p eval
"$BIN/bg-sim" --data data --sweep --json eval/sweep.json > eval/sweep.txt
: > eval/scenarios-sim.txt
for f in scenarios/*.scn; do "$BIN/bg-sim" --data data --check "$f" >> eval/scenarios-sim.txt || true; done
grep -c ' -> PASS' eval/scenarios-sim.txt
