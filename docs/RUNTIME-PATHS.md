# Runtime paths on the secure image

Every file, directory, channel name and option-supplied path a bolusguard component reads, writes or
creates when slm runs it at boot (`system/slm/bolusguard.xml`, started from the image's `post_start`),
found by grepping `src/`, `tools/`, `system/slm/` and `system/secpol/` for `open/fopen/openat/mkdir/
name_attach/name_open/getenv/--*-file`. "Login" means an unprivileged ssh login (qnxuser, uid 1000).
Rows marked **tried** were attacked from such a login (plant, write, create, symlink, rename, remove);
the logs are in `results/qemu/r15/` and `results/qemu/r14/`.

| Path / name | Used by (how) | Owner, mode on the image | Can a login create, write or replace it? | Checked |
|---|---|---|---|---|
| `/data/bg/run` | pumpd writes the shared therapy clock here | 2101:2101 0755, made by the image | no | tried |
| `/data/bg/run/bg-t0` | shared therapy clock; pumpd creates it `O_EXCL|O_NOFOLLOW`, readers check dir and file owner and mode | file 0644 | no | tried |
| `/data/bg/run/dosectl` | state dir of the test controller `dosectl-test` (S07 counter, S15 report) | 2104:2104 0700, made by the image | no: cannot list, enter, write or replace it | tried |
| `/data/bg/run/dosectl/dosectl.crashloop`, `dosectl.report` | `dosectl-test` only, after its uid drop: `openat` + `O_NOFOLLOW`, file must be its own, regular, one link, not group/world writable, content `1..1000`; otherwise treated as absent | 0600 | no | tried (counters and symlinks) |
| `/tmp/bgslm/*`, `/tmp/dosectl.crashloop`, `/dev/shmem/bg-t0`, `/dev/shmem/bg-dosectl.beat`, `/dev/shmem/bolusguard/*` | nothing: the deployed `dosectl` has the fault hooks compiled out (`strings` finds no state-file name) and no component reads these | world-writable dirs | yes, with no effect | tried (planted, survived a reboot, no effect) |
| `/dev/name/local/bolusguard` | bolusguard `name_attach`; dosectl, cgmfeed, bgprobe `name_open` | secpol channel rules | squat refused | tried |
| `/dev/name/local/bg-watch` | bgwatch `name_attach`; dosectl beat `name_open` | only `dosectl_t` may connect | squat refused, connect refused | tried |
| `/dev/pump0` | pumpd resource manager (`secpol_resmgr_attach`); bolusguard opens it to command | 2101:2100 0660; `pump:command` only for `bolusguard_t` | no; a login cannot read it either | tried |
| `/proc/<pid>/exefile`, `/proc/<pid>/ctl` | bgwatch, to verify the controller pid | procfs | no | |
| `/dev/slog2/*` | every component's audit log | slogger2, one buffer set per process | no | |
| `/data/bg/bin/*` | slm exec | root 0555, not group/world writable | no | tried |
| `/data/bg/system/slm/*.xml` | slm config | root 0444 | no | tried |
| `/data/bg/data/{replay,profiles}/*`, `/data/bg/scenarios/*` | `--recording`, `--profile`, `--policy`, `--scenario` | root 0444, dirs 0755 | no | tried |
| `/data/bg/log/slm.out` | slm's stdout, from `post_start` | root 0700 dir | no | |
| `/tmp/bg-e2e-XXXXXX` | the test harness `bg-e2e` only (never on the slm path): `.out` files, policy copy | mkdtemp | harness only | |

Notes
- Crash-loop **detection** is bolusguard's own count of controller deaths seen over IPC (3 in 60 s). It
  reads no file. The counter file above only drives the S07 fault injector in `dosectl-test`; an
  untrusted or malformed counter counts as absent, so it can never make a controller crash.
- Host builds keep `--run` (Unix sockets); on QNX no product component uses a run directory for IPC.
