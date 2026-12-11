#!/bin/sh
# The supervision demo on the target (root, secure image; the video shows it): kill the supervisor, freeze the controller, then freeze it
# twice more while a qnxuser login runs 4 x SCHED_FIFO 19. The storm part runs at priority 25 (above the
# login cap) so this shell keeps printing; every component it watches runs higher still.
c() { printf '\033[2m# %s\033[0m\n' "$*"; }
if [ "${1:-}" != stage2 ]; then
  sh /data/bg/tools/demo_start_qnx.sh; /data/bg/bin/bgprobe status
  c "kill the supervisor itself"
  sh /data/bg/tools/demo_killsup_qnx.sh
  c "freeze the dose controller, the way a hung app would"
  sh /data/bg/tools/demo_hang_qnx.sh
  exec on -T bg_harness_t -p 25 sh "$0" stage2
fi
c "waiting for qnxuser: bin/bgload --threads 4 --prio 19 (the highest a login may take)"
i=0; while [ $i -lt 300 ]; do n=$(pidin -F "%a %U %N" | awk '$2==1000 && $3=="bgload"' | wc -l); [ "$n" -ge 1 ] && break; sleep 0.2; i=$((i+1)); done
sh /data/bg/tools/demo_hang_qnx.sh storm 2
sleep 3
sh /data/bg/tools/demo_hang_qnx.sh again
c "3 controller deaths inside a minute: crash loop; basal continues, boluses refused until a person acknowledges"
sleep 45
/data/bg/bin/bgprobe events 64 | grep -E "CRASH_LOOP|DEADMAN|VETO" | tail -6
c "the clinician acknowledges"
/data/bg/bin/bgprobe ack; /data/bg/bin/bgprobe status
