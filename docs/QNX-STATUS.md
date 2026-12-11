# What runs on QNX today

Compilers: the 8.0 SDP's own `qcc`/`q++` (GCC 12.2.0, SDP build 141), driven by `cmake/qcc/x86_64.cmake` and
`cmake/qcc/aarch64le.cmake`. Both targets build with 0 warnings (`results/qnx-build/`).

Target: an x86_64 QEMU guest made with `mkqnximage --secpol=secure` from
`system/secpol/bolusguard.pol`, with `procnto -P 21` so a login can take SCHED_FIFO 1-20 at most.
`tools/make_secure_image_host.sh` builds it; the stack is part of that image and slm starts it at boot.

| Item | File | On QNX |
|---|---|---|
| Supervisor channel: `ChannelCreate(_NTO_CHF_FIXED_PRIORITY)` + `name_attach`, `MsgReceive`/`MsgReply`/`MsgError`; clients `name_open`/`MsgSend` | `src/platform/qnx/msg_qnx.cpp` | runs; 22/22 scenarios |
| Deadlines as `timer_create` pulses (`SIGEV_PULSE_INIT`, `TIMER_ABSTIME`), periodic pump refresh pulse | `msg_qnx.cpp` | runs |
| Controller death from `_PULSE_CODE_DISCONNECT`, pump-driver death from `_PULSE_CODE_COIDDEATH` | `msg_qnx.cpp`, `src/apps/bolusguard_main.cpp` | runs (S07: controller exits; S20, S22: pump driver dies) |
| Per-request permission check in custom class `bolusguard` (`secpol_check_permission`) | `msg_qnx.cpp` | runs; refusals seen in S15 and from a login |
| `/dev/pump0` resource manager: `secpol_resmgr_attach`, single writer, `io_devctl`, `io_read`, 5 ms `pulse_attach` motor tick, dead-man, stall watchdog at priority 100 | `src/platform/qnx/pumpd_resmgr.cpp` | runs; root FIFO 63 stall stopped the motor in 25 ms |
| `mlockall` in bolusguard and pumpd before `/dev/pump0` can be opened, in bgwatch before the uid drop | `src/platform/qnx/rt_qnx.cpp`, `src/apps/bolusguard_main.cpp`, `pumpd_resmgr.cpp`, `src/apps/bgwatch_main.cpp` | runs |
| `ClockCycles`, `SCHED_FIFO`, tracelogger user events, slog2 audit buffer | `src/platform/qnx/rt_qnx.cpp` | runs; latency numbers in README |
| Security policy: one type per process, channel-connect rules, custom classes `pump` and `bolusguard`, test type `bg_harness_t` | `system/secpol/bolusguard.pol` | compiled by `secpolcompile`, booted, enforced |
| Boot launch and restart with slm, real-time product config | `system/slm/bolusguard.xml` | started at boot from the image |
| 600x replay demo config (same processes, shared therapy clock, S18 day) | `system/slm/bolusguard-replay.xml` | runs; the video's supervision scene |
| Hung-controller watchdog (`bgwatch`, beat channel checked with `MsgInfo` + `ConnectClientInfo`) | `src/apps/bgwatch_main.cpp` | runs; hung controller replaced in about 1 s, also under a login's 4 x FIFO 19 storm |

HAM was the first choice for restarting a hung controller. On the secure image HAM saw the missed
heartbeat but none of its actions ran, in every variant tried (`results/qemu/r11/`). The controller
watchdog is now `bgwatch` plus slm, and nothing in the shipped binaries or configs links or starts HAM.

Not run yet: the aarch64le build on a board (it cross-compiles with 0 warnings; this SDP install has no
aarch64 QEMU startup binary), and the SDL2 console on QNX Screen (the console runs on the Linux host
against the same scenarios).
