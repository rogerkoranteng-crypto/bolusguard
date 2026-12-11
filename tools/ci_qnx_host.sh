#!/bin/bash
# One command, CI style: qcc build -> secure image -> boot QNX 8.0 under KVM -> boot stack, login probes,
# every fault scenario, supervision demo -> recall board (shipped and projection-ablated) -> the five QNX
# ablations -> the procnto -P reboot pair -> VM stopped by its pidfile. Exits non-zero if the shipped build
# fails anything, or if an ablated build does NOT fail the way its claim says it must.
#   source ~/qnx800/qnxsdp-env.sh
#   BG_VM_DIR=<empty dir> BG_VM_PORT=<free port> BG_KEY=<private key> OUT=<log dir> bash tools/ci_qnx_host.sh
set -uo pipefail
source "$(dirname "$0")/vm_env.sh"
: "${BG_VM_DIR:?}"; OUT=${OUT:?set OUT to a log directory}; mkdir -p "$OUT"
: "${QNX_TARGET:?source qnxsdp-env.sh first}"
D=$(cd "$(dirname "$0")" && pwd)
B=$BG_REPO/out/nto-x86_64
fails=0
check() {  # check NAME COMMAND...: record PASS/FAIL of a shell test
  local n=$1; shift
  if "$@" >/dev/null 2>&1; then echo "PASS  $n" | tee -a "$OUT/verdict.txt"; else echo "FAIL  $n" | tee -a "$OUT/verdict.txt"; fails=$((fails+1)); fi
}
has() { grep -qE "$2" "$OUT/$1"; }
num() { grep -oE "$2=[-0-9.]+" "$OUT/$1" | sed -n "${3:-1}p" | cut -d= -f2; }
lt() { awk -v a="$1" -v b="$2" 'BEGIN{exit !(a != "" && a+0 >= 0 && a+0 < b+0)}'; }
: > "$OUT/verdict.txt"
stop_vm() { [ -f "$BG_VM_DIR/output/qemu.pid" ] && kill "$(cat "$BG_VM_DIR/output/qemu.pid")" 2>/dev/null; sleep 2; }
trap stop_vm EXIT

echo "## 1. qcc builds"
for arch in x86_64 aarch64le; do
  { cmake -S "$BG_REPO" -B "$BG_REPO/out/nto-$arch" -DCMAKE_TOOLCHAIN_FILE="$BG_REPO/cmake/qcc/$arch.cmake" -DBG_BUILD_CONSOLE=OFF &&
    cmake --build "$BG_REPO/out/nto-$arch" --parallel; } > "$OUT/qcc-$arch.log" 2>&1
  check "qcc $arch builds, 0 warnings" sh -c "tail -1 '$OUT/qcc-$arch.log' | grep -q 'Built target' && ! grep -q 'warning:' '$OUT/qcc-$arch.log'"
done

echo "## 2. image, boot, boot stack, login probes, scenarios, supervision (tools/demo_all_host.sh)"
OUT="$OUT" bash "$D/demo_all_host.sh" > "$OUT/demo-all.log" 2>&1
check "boot stack running, no motor stop since boot (a stall-watchdog stop here means the host starved the VM: see BUILD.md)" sh -c "grep -q '^mode RUNNING' '$OUT/boot-stack.log' && grep -q 'no motor stop since boot' '$OUT/boot-stack.log'"
check "every fault scenario passes" has scenarios.log ' 0 failed'
check "qnxuser cannot write /dev/pump0 or take FIFO 21" sh -c "grep -q 'cannot create /dev/pump0' '$OUT/login-probes.log' && grep -q 'prio 21 rc=3' '$OUT/login-probes.log'"

echo "## 3. test-only ablation kit -> /data/bg/ab (never in the image)"
bg_root "mkdir -p /data/bg/ab/proj"
scp -q -P "$BG_VM_PORT" $BG_SSH_OPTS "$B"/{bolusguard,bolusguard-noprio,bolusguard-nopulse,bolusguard-ablated,pumpd,pumpd-noperm,bg-qnxab,dosectl,bgload} root@127.0.0.1:/data/bg/ab/
bg_root "chmod 555 /data/bg/ab/*; cp /data/bg/bin/* /data/bg/ab/proj/; cp /data/bg/ab/bolusguard-ablated /data/bg/ab/proj/bolusguard"

echo "## 4. recall board: shipped, then the projection ablation"
bg_root "sh /data/bg/tools/recall_board_qnx.sh" > "$OUT/recall-board-shipped.log" 2>&1
bg_root "BIN=/data/bg/ab/proj sh /data/bg/tools/recall_board_qnx.sh" > "$OUT/recall-board-ablated.log" 2>&1
check "recall board, shipped: 12 of 14 refused, 0 runs failed" has recall-board-shipped.log '14 wrong commands, 12 refused, 2 let through; 0 runs failed'
check "recall board, no projection: runs fail" sh -c "grep -E 'runs failed' '$OUT/recall-board-ablated.log' | grep -vq '; 0 runs failed'"

echo "## 5. QNX ablations"
bash "$D/ab_perm_host.sh" > "$OUT/pump-permission.log" 2>&1
check "pump:command: shipped pumpd refuses root" sh -c "awk '/== pumpd,/{f=1} /== pumpd-noperm/{f=0} f' '$OUT/pump-permission.log' | grep -q 'RESULT opened=1' && exit 1 || exit 0"
check "pump:command: without it, root starts a bolus" sh -c "awk '/== pumpd-noperm/{f=1} f' '$OUT/pump-permission.log' | grep -q 'returned 0 (accepted)'"
bash "$D/ab_supervision_host.sh" > "$OUT/supervisor-kill.log" 2>&1
check "slm: bolusguard back before the 1 s dead-man, motor never stopped" sh -c "lt() { awk -v a=\"\$1\" -v b=\"\$2\" 'BEGIN{exit !(a+0 >= 0 && a+0 < b+0)}'; }; r=\$(grep RESULT '$OUT/supervisor-kill.log' | sed -n 1p); echo \"\$r\" | grep -q 'motor_stopped_ms=-1.0' && lt \$(echo \"\$r\" | grep -oE 'supervisor_back_ms=[0-9.]+' | cut -d= -f2) 1000"
check "no slm: dead-man stops the motor within 1 s" sh -c "grep RESULT '$OUT/supervisor-kill.log' | sed -n 2p | grep -qE 'motor_stopped_ms=(9[0-9]{2}|[0-8][0-9]{2})\.'"
check "no dead-man: motor still running 10 s after the supervisor died" sh -c "grep RESULT '$OUT/supervisor-kill.log' | sed -n 3p | grep -q 'motor_running_at_end=1'"
N=${N_SLM:-5} bash "$D/ab_slm_repeat_host.sh" > "$OUT/slm-kill-repeat.log" 2>&1
check "slm repeat: every kill back, motor never stopped" sh -c "! grep -q STOPPED '$OUT/slm-kill-repeat.log' && ! grep RESULT '$OUT/slm-kill-repeat.log' | grep -q 'supervisor_back_ms=-1.0'"
bash "$D/ab_prio_host.sh" > "$OUT/fixed-priority.log" 2>&1
check "fixed priority: shipped keeps the pump running under a FIFO-20 spin" sh -c "awk '/== bolusguard\$/{f=1} /== bolusguard-noprio/{f=0} f' '$OUT/fixed-priority.log' | grep -q 'motor_running_at_end=1'"
check "fixed priority: without it the dead-man trips" sh -c "awk '/== bolusguard-noprio/{f=1} f' '$OUT/fixed-priority.log' | grep -q 'dead-man   TRIPPED'"
N=${N_PULSE:-3} bash "$D/ab_pulse_host.sh" > "$OUT/death-pulse.log" 2>&1
check "disconnect pulse: controller loss seen in under 10 ms" sh -c "awk '/== bolusguard\$/{f=1} /== bolusguard-nopulse/{f=0} f' '$OUT/death-pulse.log' | grep RESULT | grep -qvE 'controller_lost_ms=[0-9]\.' && exit 1 || exit 0"
check "disconnect pulse: without it, over 1 s" sh -c "awk '/== bolusguard-nopulse/{f=1} f' '$OUT/death-pulse.log' | grep RESULT | grep -qE 'controller_lost_ms=1[0-9]{3}\.'"

echo "## 6. procnto -P 21: the same image with and without the cap (two reboots)"
bash "$D/ab_cap_host.sh" > "$OUT/priority-cap.log" 2>&1
check "-P 21: qnxuser refused FIFO 63, motor untouched" sh -c "awk '/== boot ifs-cap.bin/{f=1} /== boot ifs.bin/{f=0} f' '$OUT/priority-cap.log' | grep -q 'not granted' && ! awk '/== boot ifs-cap.bin/{f=1} /== boot ifs.bin/{f=0} f' '$OUT/priority-cap.log' | grep -q TRIPPED"
check "no cap: qnxuser FIFO 63 stalls the motor tick" sh -c "awk '/== boot ifs.bin/{f=1} f' '$OUT/priority-cap.log' | grep -q 'TRIPPED'"

echo
cat "$OUT/verdict.txt"
echo "$fails check(s) failed; logs in $OUT"
[ $fails -eq 0 ]
