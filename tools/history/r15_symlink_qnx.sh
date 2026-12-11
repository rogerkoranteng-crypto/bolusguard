#!/bin/sh
# Archived: produced the logs under results/qemu/ for the image of its day (HAM, older policy names).
# Kept so those logs can be traced; the current image is driven by tools/demo_all_host.sh.
# r15 symlink attack, ON THE SECURE IMAGE as root, after tools/r15_symlink_host.sh had qnxuser plant symlinks
# at every state-file name it can reach (pointing at /etc/passwd and the slm config).
# A: slm (deployed, hook-free dosectl) runs 20 s; targets must be unchanged, 0 SIGABRT, alarms 0.
# B: test build dosectl-test, uid 2104, state dir /data/bg/run/symtest (2104, 0700) in which ROOT plants
#    dosectl.crashloop -> /etc/passwd and dosectl.report -> slm xml (a login cannot get a link in there; this is
#    the worst case of a link existing in the trusted dir). O_NOFOLLOW must refuse both; no abort; targets same.
export LD_LIBRARY_PATH=/data/bg/lib
X=/data/bg/system/slm/bolusguard-slm-qemu-secure.xml
# Refuse to start a second copy: two slm instances put two component sets side by side.
BG_UP=$(pidin -F "%a %N" | awk '$2=="slm"||$2=="pumpd"||$2=="bolusguard"||$2=="cgmfeed"||$2=="dosectl"||$2=="bgwatch"{printf "%s(%s) ", $2, $1}')
if [ -n "$BG_UP" ]; then
  echo "refusing to start: bolusguard's slm or a component is already running: $BG_UP" >&2
  echo "stop it first (slay slm, then pumpd bolusguard cgmfeed dosectl bgwatch)" >&2
  exit 3
fi
echo "== before: $(cksum /etc/passwd) | $(cksum $X)"
ls -l /tmp/bgslm /tmp/dosectl.crashloop /tmp/dosectl.report 2>&1
mkdir -p /data/bg/log; chmod 700 /data/bg/log
rm -f /data/bg/run/bg-t0; mkdir -p /data/bg/run; chown 2101:2101 /data/bg/run; chmod 755 /data/bg/run
mkdir -p /data/bg/run/dosectl; chown 2104:2104 /data/bg/run/dosectl; chmod 700 /data/bg/run/dosectl
on -T slm_t /data/bg/bin/slm -R 600/min $X < /dev/null > /data/bg/log/slm-sym.out 2>&1 &
sleep 20
echo "== A after 20 s of slm: SIGABRT lines $(grep -c 'signal 6' /data/bg/log/slm-sym.out), signal 9 lines $(grep -c 'signal 9' /data/bg/log/slm-sym.out)"
/data/bg/bin/bgprobe status
pidin -F "%a %U %N" | grep -E "dosectl|bolusguard" | grep -v grep
slay -f slm; sleep 1; slay -f pumpd bolusguard cgmfeed dosectl bgwatch 2>/dev/null; sleep 1
echo "== A targets: $(cksum /etc/passwd) | $(cksum $X)"
echo "== deployed dosectl has no state-file code: $(strings /data/bg/bin/dosectl | grep -c 'dosectl.crashloop') matches (test build: $(strings /data/bg/bin/dosectl-test | grep -c 'dosectl.crashloop'))"
D=/data/bg/run/symtest
rm -rf $D; mkdir $D; ln -s /etc/passwd $D/dosectl.crashloop; ln -s $X $D/dosectl.report; chown 2104:2104 $D; chmod 700 $D
ls -la $D
on -T dosectl_t /data/bg/bin/dosectl-test --scenario /data/bg/scenarios/S07-crash-loop.scn \
  --recording /data/bg/data/replay/1001_0_20210730.csv --profile /data/bg/data/profiles/1001_0_20210730.prof \
  --state-dir $D --user 2104:2104 > /data/bg/log/symtest.out 2>&1 &
P=$!; sleep 4
echo "== B dosectl-test pid $P still alive after 4 s (no abort): $(pidin -p $P -F '%N %U' 2>/dev/null | tail -1)"
on -T bg_harness_t /bin/sh -c "kill -9 $P"; sleep 1  # user_root_t may not signal dosectl_t
ls -la $D
echo "== B targets: $(cksum /etc/passwd) | $(cksum $X)"
slog2info 2>/dev/null | grep -E "state (dir|file)|crash-loop" | tail -5
rm -rf $D
