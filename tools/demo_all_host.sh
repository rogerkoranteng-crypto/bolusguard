#!/bin/bash
# One command from a QNX build to every on-target result: image -> boot -> boot stack check ->
# login probes -> all scenarios -> supervision demo. Logs go to $OUT.
#   source ~/qnx800/qnxsdp-env.sh
#   BG_VM_DIR=<empty dir> BG_VM_PORT=<free port> BG_KEY=<private key> OUT=<log dir> bash tools/demo_all_host.sh
set -uo pipefail
source "$(dirname "$0")/vm_env.sh"
: "${BG_VM_DIR:?}"; OUT=${OUT:?set OUT to a log directory}; mkdir -p "$OUT"
D=$(dirname "$0")
step() { echo; echo "## $*"; }
step "1. image (secure policy, procnto -P 21, stack in /data/bg)"
bash "$D/make_secure_image_host.sh" || exit 1
step "2. boot"
bash "$D/boot_secure_host.sh"; bg_wait_ssh || exit 1
sleep 8   # slm brings the stack up from post_start
step "3. the stack slm started at boot"; : > "$OUT/boot-stack.log"
bg_root "uname -a; pidin -F '%a %N %U %p %J' | grep -E 'slm|pumpd|bolusguard|cgmfeed|dosectl|bgwatch'; ls -l /dev/pump0; /data/bg/bin/bgprobe status; grep -E '^(motor|dead-man|stall)' /dev/pump0; slog2info -b pumpd | grep -E 'stall watchdog: motor|dead-man: no supervisor' || echo 'pumpd: no motor stop since boot'" >> "$OUT/boot-stack.log" 2>&1
echo "host load average at the boot check: $(cut -d' ' -f1-3 /proc/loadavg) on $(nproc) CPUs" >> "$OUT/boot-stack.log"
cat "$OUT/boot-stack.log"
step "4. what a login cannot do (qnxuser, uid 1000)"
bg_user "id; head -1 /etc/shadow; echo x > /dev/pump0; cat /dev/pump0; cd /data/bg; for p in 63 21 20; do bin/bgload --threads 1 --prio \$p --seconds 1; echo prio \$p rc=\$?; done; on -p 30 true; r=\$?; echo; echo \"on -p 30 rc=\$r\"" > "$OUT/login-probes.log" 2>&1
cat "$OUT/login-probes.log"
step "5. every fault scenario"
L="$OUT/scenarios.log" bash "$D/run_scenarios_host.sh"; rs=$?
step "6. supervision demo (replay stack, killed supervisor, 3 frozen controllers, qnxuser storm)"
OUT="$OUT/supervise.log" bash "$D/demo_supervise_host.sh"
grep -E "SIGKILL|restarted|slm started|CRASH_LOOP|VETO|alarms" "$OUT/supervise.log" | head -20
step "done: logs in $OUT; stop the guest with kill \$(cat $BG_VM_DIR/output/qemu.pid)"
exit $rs
