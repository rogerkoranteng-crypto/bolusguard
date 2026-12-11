#!/bin/sh
# Stop the bolusguard stack that slm started at boot (root shell on the secure image). slm goes first
# so it cannot restart anything; the components run as uids 2101-2105, so the kill comes from the test
# type bg_harness_t, the only one allowed to signal across those uids.
pids() { pidin -F "%a %N" | awk -v n="$1" '$2==n{print $1}'; }
for n in slm dosectl cgmfeed bgwatch bolusguard pumpd; do
  p=$(pids $n | tr '\n' ' ')
  [ -n "$p" ] && on -T bg_harness_t /bin/sh -c "kill -9 $p"
done
i=0
while [ $i -lt 50 ] && { [ -e /dev/pump0 ] || [ -e /dev/name/local/bolusguard ]; }; do sleep 0.1; i=$((i+1)); done
left=$(pidin -F "%N" | grep -cE '^(slm|pumpd|bolusguard|cgmfeed|dosectl|bgwatch)$')
echo "stack stopped ($left left)"
