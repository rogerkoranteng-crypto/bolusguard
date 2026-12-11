# results/qemu

Logs from the bolusguard image in a QNX 8.0 QEMU VM (x86_64, secure policy). The runs the README and write-up cite:
- `selling/`: the recall board (8 recalls, 14 wrong commands, 12 refused) and the pump-screen run.
- `fix1-run2/`: 22 of 22 scenarios on one boot, the login probes, kill/freeze supervision.
- `fix1-storm10/`: the 10-run supervision storm under real-time load (30 of 30 controllers replaced).
- `edge/`: the dose-number fuzz (`dose-fuzz.log`) and the qcc build logs.
- `winnable/`: the same fuzz with `--baseline 1` (fixed limits only vs bolusguard), the recall board against
  the test-only `bolusguard-ablated` and against the shipped binaries on the same boot, and qcc build logs.
- `first/`: the QNX mechanism ablations (fixed-priority channel, disconnect pulse, `pump` secpol class,
  `procnto -P 21`, slm, dead-man), each shipped against a test-only build with that one mechanism removed
  (tools/ab_*_host.sh), and `ci/`, a full run of tools/ci_qnx_host.sh.
- `r3/`: `MsgSend`-to-verdict latency and the tracelogger trace. `sweep-qnx.json`: the ShanghaiT1DM replay on QNX.

Everything else (r5-r17, r13-attempt0/1, fix1, boot-run, ...) is an earlier development run, kept as found.
