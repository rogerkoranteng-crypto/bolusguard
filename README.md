# bolusguard

bolusguard is an insulin dose verifier: its own process on QNX 8.0, between the dose app and the pump
motor. Its safety case rests on six QNX mechanisms: fixed-priority receive on the verdict channel, the
kernel's disconnect pulse, a custom secpol permission checked by the `/dev/pump0` resource manager, the
`procnto -P 21` priority ceiling, slm restart and the pump driver's dead-man. Each was measured in the QNX
8.0 VM with and without it, and the table [below](#what-each-qnx-mechanism-buys) says what each one buys.
For example, without fixed priority one verdict was held 3.0 s and the pump dead-man stopped the motor;
with it the worst verdict took 3.4 ms.

On top of that, bolusguard works out what each dose will do to the patient's glucose, because a fixed
dose limit cannot see a wrong dose that sits under it. Eight FDA insulin-pump recalls were replayed in the
VM, and bolusguard refused 12 wrong commands before the motor turned. In a run of 100,000 mistyped
doses it refused 99,497 and accepted the correct dose every time; it also refused every one of 100,000
malformed command messages. The same supervisor with only the fixed limits let 13,346 of those slips
through, 12,843 of them projecting below 70 mg/dL. The raw logs are under results/qemu (recall-board.log in selling, the fuzz logs in edge
and winnable, the mechanism logs in first).

The dose controller in a pump (bolus calculator, entry screens, schedules, app link) is large and
changes often. Its bugs have reached patients: the FDA recalled the Omnipod 5 app because a decimal
point typed first was not recorded (Z-0591-2024, Class I, 27,000 users), its iOS app because "0,1"
was read as 1 unit (Z-2016-2025), Omnipod DASH calculators that used glucose readings more than 10
minutes old or stopped subtracting insulin on board (Z-1553-2020, Z-2164-2020), and the t:connect app
because a crash loop drained the pump and stopped insulin (Z-1609-2024, Class I). In the US, insulin
causes about 97,600 emergency visits a year for hypoglycaemia and dosing errors (Geller et al., JAMA
Intern Med 2014); in England insulin overdose is still a Never Event, reported 11 times in 2024-25.

bolusguard sits between that controller and the motor. It is small, runs at higher priority, and is
the only process the security policy lets write to `/dev/pump0`. Every bolus and basal command reaches it
by `MsgSend()` and gets a verdict and a reason before anything moves. When the controller dies, hangs,
or sends garbage, bolusguard keeps the last safe basal for a bounded time and then stops delivery and
raises an alarm. If bolusguard itself dies, the pump driver stops the motor on its own.

![Motor overdelivery stopped](docs/img/S08-motor-overdelivery.png)

## What each QNX mechanism buys

Each row is the shipped build against a test-only build with that one mechanism removed, run the same way
in the QNX 8.0 VM (secure image). The ablated binaries (`bolusguard-noprio`, `bolusguard-nopulse`,
`pumpd-noperm`, `bolusguard-ablated`) and the probe `bg-qnxab` are built by CMake for QNX and are never
in the image; they are copied to `/data/bg/ab` for the run. Logs: `results/qemu/first/`.

| QNX mechanism | Test | Shipped | Removed | Script, log |
|---|---|---|---|---|
| `_NTO_CHF_FIXED_PRIORITY` on bolusguard's channel | priority-10 controller on CPU 1 sends 20,000 refused boluses; a FIFO-20 spinner takes CPU 0 (bolusguard, pumpd) for 3 s | bolusguard `50f RECEIVE`; worst `MsgSend` to verdict 3.4 ms; pump dead-man ok | `bolusguard-noprio 20f READY` behind the spinner; worst verdict 3,001 ms; dead-man stopped the motor 0.9 s into the spin | `ab_prio_host.sh`, `fixed-priority.log` |
| `_PULSE_CODE_DISCONNECT` | controller SIGKILLed 5 times, no slm or bgwatch; bolusguard polled every 1 ms | CONTROLLER_LOST in 1.1-1.9 ms; CRASH_LOOP raised at the 3rd death | 1,486.2-1,489.1 ms (1,500 ms heartbeat deadline); CRASH_LOOP never raised | `ab_pulse_host.sh`, `death-pulse.log` |
| Custom secpol class `pump` (`pump:command`, `pump:status`) checked in `io_open` | write open of `/dev/pump0` and a 5 U bolus with the writer slot free (as during a supervisor restart) | root (`user_root_t`), `dosectl_t`, qnxuser: EPERM | root: open allowed, bolus accepted, 0.252 U delivered in 10 s; `dosectl_t` still refused by the kernel's channel rule; qnxuser by the 0660 mode | `ab_perm_host.sh`, `pump-permission.log` |
| `procnto -P 21` | same image booted with and without `-P 21` (`ifs-cap.bin`, `ifs.bin`); qnxuser runs 2 x SCHED_FIFO 63 for 5 s | `SCHED_FIFO 63 not granted`; motor enabled, stall trips 0 | granted; motor tick silent 5,003 ms; the 20 ms stall watchdog stopped the pump; supervisor STOPPED | `ab_cap_host.sh`, `priority-cap.log` |
| slm restart | bolusguard SIGKILLed; `/dev/pump0` read every 2 ms | 20 of 20 kills: back in 305.7-311.2 ms, motor never stopped | without slm: dead-man stop at 929.7 ms, still stopped 10 s later | `ab_slm_repeat_host.sh`, `slm-kill-x20.log`; `ab_supervision_host.sh`, `supervisor-kill.log` |
| pumpd dead-man (1,000 ms) | as above, no slm | motor stopped 929.7 ms after the kill | `--deadman-ms 3600000`: motor running at 0.30 U/h 10 s later with no supervisor | `supervisor-kill.log` |

One command reruns everything, CI style: `tools/ci_qnx_host.sh` builds with qcc (x86_64 and aarch64le),
makes the secure image, boots it under KVM, runs the boot checks, login probes, 22 scenarios, supervision
demo, the recall board shipped and projection-ablated, every ablation above and the `-P` reboot pair, stops
the VM by its pidfile, and exits non-zero if the shipped build fails a check or an ablated build passes one
it should fail (BUILD.md section 3).
A full run on a fresh image is in `results/qemu/ci/`: 19 of 19 checks passed (`verdict.txt`), including a
boot check that the stack is RUNNING with no pump stop since boot, and the ablation results repeat those
above (for example: verdict held 3,001 ms without fixed priority, worst 1.0 ms with it; controller loss in
1.5-2.0 ms with the pulse, 1,490-1,492 ms without).

## What it checks

Hard limits (single bolus, basal rate, insulin on board, per hour, per 24 h); glucose low at the time
of a bolus; projected glucose after the bolus (a bolus that declares no food is judged as a
correction and needs a glucose value; a meal whose carbs were not counted is refused during a low
suspend, needs at least 80 mg/dL, and is capped at 0.3 x daily dose, graded down to a quarter of that
at 80 mg/dL); whether the calculator used a fresh glucose value that
matches the sensor; an independent recomputation of calculator boluses with its own insulin-on-board
ledger; duplicate, late, malformed and wrong-session messages; low and predicted-low suspend that the
controller cannot override; controller heartbeat deadline, death and crash loops (a crash-looping
controller keeps basal but may not bolus); sensor loss; pump refusals (nothing is booked that the
pump did not take); pump-driver death and restart (reopened, still stopped until acknowledged); and the motor's delivery count against what was authorised. The full list with tests is in
[docs/HAZARDS.md](docs/HAZARDS.md), including what it does not catch.

## On the target: QNX 8.0 on x86_64 QEMU

Compiled by qcc 12.2.0 from SDP 8.0 (Build 141) for x86_64 and aarch64le, 0 warnings. The target is a
mkqnximage QEMU guest (2 vCPUs, KVM, 1 GB) built with `--secpol=secure` from
`system/secpol/bolusguard.pol` and booted with `procnto -P 21`, so a login gets SCHED_FIFO 1-20 at
most. The stack is part of the image: slm starts it at boot from `system/slm/bolusguard.xml`, each
component under its own uid and secpol type. One command reproduces the table:
`OUT=<dir> bash tools/demo_all_host.sh` (BUILD.md section 3). Logs are under `results/qemu/`.

| What | Result | Log |
|---|---|---|
| Boot | slm, pumpd (uid 2101, FIFO 55 + watchdog 100), bolusguard (2102, 50), cgmfeed (2103, 40), dosectl (2104, 30), bgwatch (2105, 45) running after boot; `/dev/pump0` 0660 2101:2100 | `fix1-run2/boot-stack.log` |
| All fault scenarios | **22/22 PASS on one boot**, real typed non-root processes, rc 0 each, no leftover process | `fix1-run2/scenarios.log` |
| A login (qnxuser, uid 1000) | `/etc/shadow`, write and read of `/dev/pump0`, `on -p 30`: refused; `bgload` at FIFO 63 and 21: refused (rc 3); FIFO 20: granted | `fix1-run2/login-probes.log` |
| Supervision under a login's storm | SIGKILL bolusguard: slm restarts it in about 0.3 s; three frozen controllers, two of them inside a qnxuser 4 x FIFO 19 storm, killed by bgwatch and replaced 0.9-1.0 s later (100 ms polling in the demo script; up to 1.8 s across the 10-run storm below); the third death in a minute raises CRASH_LOOP and the next boluses are refused until a person acknowledges | `fix1-run2/supervise.log` |
| The storm demo, 10 times on one boot | 9 of 10 runs clean; in run 6 pumpd's own 20 ms motor-tick watchdog saw a 21 ms gap during the storm and stopped the pump (alarm, delivery locked until acknowledged). Supervisor restarted 10/10, frozen controllers replaced 30/30 | `fix1-storm10/storm-tally.txt`, `fix1-storm10/pumpd-slog.txt` |
| Latency | `MsgSend` to verdict, 20 000 refused commands: p50 28 us, p99 85 us idle; p50 30 us, p99 107 us with 4 x FIFO 30 load. Inside bolusguard (tracelogger user events): p99 13.7 us idle, 24.1 us loaded | `r3/latency-bench.log`, `r3/trace/supervisor-latency.txt` |
| Same decisions as the host | `bg-sim --sweep` over 217 real boluses on the target: byte-identical to the Linux result | `sweep-qnx.json` |

Who may touch the pump: only `bolusguard_t` holds `pump:command`. `pump:status` (read) is held by
bolusguard, slm (its start-up wait opens the device) and the root shell; a login has no pump
permission at all, and `/dev/pump0` is 0660 to the pump group on top of that.

Earlier runs, including the attacks a login tried on the shared clock, the heartbeat, planted
crash-loop counters and symlinks, and the root FIFO 63 stall that the pump's priority-100 watchdog
stopped in 25 ms, are in `results/qemu/<run>/`.

## The pump screen and the recall board

Every refusal and alarm comes with a next step for the person holding the pump ("Enter the carbs to continue,
or take 2.8 U or less"). There is one for each of the 39 rules (`src/core/next_step.cpp`; a unit test fails
if a rule has none). `bg-e2e --screen yes` prints each refusal as the pump screen shows it: on the QNX guest,
the 22 scenarios gave 25 refusals and 24 alarms, all with a next step (`results/qemu/selling/scenarios-screen-board.log`).

The recall board (`src/core/recall_board.cpp`, `bg-e2e --board yes`, `tools/recall_board_qnx.sh`) takes every
scenario that names an FDA recall, works out from the scenario file which commands the recalled defect made
wrong, and matches each one to bolusguard's verdict in the run. In the VM: 11 replays of 8 recalls, 14 wrong
commands, 12 refused, 2 let through (2 U at 169 mg/dL projects to 71 mg/dL and 1 U at 164 mg/dL to 122 mg/dL, both above the 70 mg/dL floor; the typo is in the dose app, and `CommandMsg` carries only the number). Each row names
the paragraph of 21 CFR 880.5730 it speaks to; the text is in `docs/sources/21-CFR-880.5730.txt`
(`results/qemu/selling/recall-board.log`).

## Dose-number fuzz: 100,000 mistyped doses

`bg-fuzz` (`src/apps/fuzz_main.cpp`) works out the right dose for a patient from one of the 11 real
profiles in `data/profiles` at a random glucose (90-320 mg/dL): a correction, a counted meal, or a
calculator bolus. It types that dose as text and puts it through one of five entry slips: the three
recalled parser defects from `src/core/scenario.cpp` (leading point dropped, Z-0591-2024; comma ignored,
Z-2016-2025; digit doubled, Z-0132-2026), or the decimal point moved one or two places right. The right
dose goes to one fresh supervisor and the slipped dose to another, both through `Supervisor::on_command()`,
the call the bolusguard process makes after `MsgReceive()`. A fresh supervisor per dose means no refusal
comes from insulin an earlier fuzz dose put on board. Then 100,000 malformed command messages: flipped bits,
wrong lengths, random bytes, out-of-range fields with a valid CRC, wrong type or version.

Built with qcc and run as qnxuser in the QNX 8.0 VM, seed 1 (`results/qemu/edge/dose-fuzz.log`):

| Entry slip | Doses | Refused | Let through |
|---|---|---|---|
| Leading point dropped (Z-0591-2024) | 20,186 | 19,825 | 361 |
| Comma ignored (Z-2016-2025) | 19,163 | 19,137 | 26 |
| Digit doubled (Z-0132-2026) | 20,261 | 20,261 | 0 |
| Point one place right (x10) | 20,276 | 20,160 | 116 |
| Point two places right (x100) | 20,114 | 20,114 | 0 |
| **All slipped doses** | **100,000** | **99,497** | **503** |
| The right doses (control) | 100,000 | 0 | 100,000 accepted |
| Malformed command messages | 100,000 | 100,000 | 0 |

The right doses are worked out from the same patient profile bolusguard holds, so 100,000 of 100,000
accepted shows the checks cost no correct dose (no false refusals). The refusals came from the
single-bolus limit (86,654), the projected-glucose floor (12,696) and the
independent calculator check (147). The 503 let through were all 1 U or less, and by the patient's own
sensitivity none takes glucose below 70 mg/dL: the same kind of dose as the two let through on the recall
board, where a slip and an intended dose are the same number. The output is byte-identical to the Linux
build's (`eval/dose-fuzz-host.txt`), and ctest runs 2,000 of each (`fuzz/dose-numbers`), failing if any
malformed message is accepted.

**Baseline: fixed limits only.** `bg-fuzz --baseline 1` sends every slipped dose to a third fresh supervisor
with the glucose projection and the calculator cross-check switched off (`limits_only()` in
`src/apps/fuzz_main.cpp`): the same code with the fixed limits a pump already has. Run in the QNX VM as
qnxuser, seed 1 (`results/qemu/winnable/dose-fuzz-baseline.log`, byte-identical to
`eval/dose-fuzz-baseline-host.txt`):

| Entry slip | Doses | Fixed limits only: let through | bolusguard: let through |
|---|---|---|---|
| Leading point dropped (Z-0591-2024) | 20,186 | 10,593 | 361 |
| Comma ignored (Z-2016-2025) | 19,163 | 829 | 26 |
| Digit doubled (Z-0132-2026) | 20,261 | 0 | 0 |
| Point one place right (x10) | 20,276 | 1,780 | 116 |
| Point two places right (x100) | 20,114 | 144 | 0 |
| **All** | **100,000** | **13,346** (12,843 projecting under 70 mg/dL, 11,970 under 40) | **503** (none under 70) |

On the recall board the same split holds: 4 of the 12 refusals came from a fixed limit (11 U, 22 U,
11 U/h, 5 U/h); the other 8 needed glucose, insulin on board, sensor age or the message sequence.

**Ablation on the target.** `bolusguard-ablated` (CMakeLists.txt, `BG_ABLATE_PROJECTION` in
`src/apps/bolusguard_main.cpp`) is a test-only build that is never put in the image: the same supervisor with
the glucose projection and calculator check off. Run through the recall board in the QNX VM with every other
binary the image's own (`BIN=/tmp/abl/bin sh tools/recall_board_qnx.sh`), it let 5 of 14 wrong commands
through: S01's 3 U and 5 U and S02's 5 U joined the two that get through anyway, and S01 and S02 failed
their expectations (`results/qemu/winnable/recall-board-ablated.log`). The shipped binaries on the same boot:
12 of 14 refused, 0 runs failed (`results/qemu/winnable/recall-board-shipped.log`).

## Carb counts and the 32.7% refusal rate

The replay data records no carb counts, so every recorded bolus replays as a meal of unknown size,
and bolusguard refuses 71 of 217 (32.7%). In use, a meal bolus would need a carb entry. A pump
that asks for one turns most of these refusals into an ordinary projection check. Read the replay
as a worst-case stress test of the uncounted-meal rules, not as the rate a patient would see. We
cannot show from this data how many would pass with counts entered.

## Results (Linux host)

- 84 unit tests (`bg-tests`); 21 fault scenarios and 1 clean real day, each run in the simulator (S15 only with
  processes) and again with the real processes; 1 real-data sweep; the dose-number fuzz. **47/47 ctest green**
  (`eval/ctest-host.txt`).
- **Real data**: 11 pump recordings from the ShanghaiT1DM dataset (CC BY 4.0), 139,496 minutes, 217
  boluses the ward actually gave (`eval/sweep.json`). The dataset records no carb counts, so every
  recorded bolus replays as a meal of uncounted size.
  - bolusguard refused **71 of them (32.7%)**: 30 during a low suspend (12 with the sensor at or below
    70 mg/dL), 33 above the uncounted-meal cap (28 of them below 150 mg/dL, where the cap is graded down
    so that a tenfold entry error is caught), 7 where insulin still acting would cause a low, 1 under
    80 mg/dL. Each refusal asks for a carb count or for glucose to recover. Without carb counts a
    supervisor cannot tell a real 7 U meal bolus at 110 mg/dL from a 0.7 U entry gone wrong; that is
    the price of refusing the second. A pump would ask for the count; this data cannot show what
    would then pass.
  - It held basal (low-glucose suspend) for **13.7% of all recorded time** (19,052 minutes; 33% on one
    recording). The sensor read 70 mg/dL or less for 9,045 of those minutes; the rest were predicted
    lows and minimum hold time. Several recordings sit at the sensor floor for hours, and capillary
    glucose in this dataset often ran higher than the sensor, so part of this is likely sensor
    under-reading.
  - The calculator and IOB-mismatch rules never fire on this data; scenarios and unit tests cover them.
- Recall re-creations: the decimal, comma and duplicated-digit entry defects, the stale-glucose and
  missing-IOB calculators and the crash loop are each a scenario file and a test, as are the
  decimal defect on an uncounted meal, a repeated command, a corrupt command, a hung controller, a
  lost sensor, a killed supervisor, a killed and a restarted pump driver, a pump that refuses a bolus
  and an over-delivering motor (stopped 0.32 to 0.47 U past the command, S08).
- One honest miss is a test too: "0,1" read as 1 U at 164 mg/dL passes, because 1 U is a safe dose there (S02).
- Host round trip controller -> bolusguard -> verdict, Unix-socket stand-in, not QNX: median 9 us idle,
  10 us with all 22 cores loaded; worst case 2.2 ms idle and 7.4 ms loaded (`eval/latency-host.json`).
  The QNX latency measured with tracelogger is in the QNX section above.

## Which QNX call does which job

| QNX feature | Where |
|---|---|
| Native message passing: `name_attach`, `MsgReceive`, `MsgReply`, `MsgError`, `name_open`, `MsgSend` | `src/platform/qnx/msg_qnx.cpp` |
| Timer pulses as deadlines (`timer_create` + `SIGEV_PULSE_INIT`, `TIMER_ABSTIME`): no polling | `QnxServer::arm_deadline`, `set_periodic` in `msg_qnx.cpp`; loop in `src/apps/bolusguard_main.cpp` |
| Kernel pulses as instant death detection: `_PULSE_CODE_DISCONNECT` (controller gone), `_PULSE_CODE_COIDDEATH` (pump driver gone) | `msg_qnx.cpp`, `controller_gone()` and `PC_SERVER_GONE` in `bolusguard_main.cpp` |
| Resource manager `/dev/pump0` (`secpol_resmgr_attach`, `io_open`, `io_devctl`, `io_read`, `pulse_attach` dead-man tick) | `src/platform/qnx/pumpd_resmgr.cpp`, `pump_devctl.h` |
| Security policy: types, channel-connect rules, custom classes `pump` and `bolusguard` checked with `secpol_check_permission`, type drop with `secpol_transition_type` | `system/secpol/bolusguard.pol`, `msg_qnx.cpp`, `pumpd_resmgr.cpp`, `rt_qnx.cpp` |
| Priorities: `SCHED_FIFO` (pumpd 55, bolusguard 50, sensor 40, controller default); both channels use `_NTO_CHF_FIXED_PRIORITY`, so the receive threads keep their own priority (pumpd 55, bolusguard 50) whatever the sender's | `rt_qnx.cpp`, `msg_qnx.cpp` header comment |
| tracelogger user events at command-in and verdict-out, `ClockCycles` latency histogram | `trace()` in `rt_qnx.cpp`, `MT_STATS`, `tools/latency_qnx.sh` |
| slog2 audit trail of every verdict and alarm | `log_open`/`log_line` in `rt_qnx.cpp`, `flush_audit` in `bolusguard_main.cpp` |
| Hung-controller watchdog: `bgwatch` on a fixed-priority channel, a `timer_create` check pulse, beat sender checked with `MsgInfo` + `ConnectClientInfo` | `src/apps/bgwatch_main.cpp` |
| Boot start and restart with slm (product config; the 600x replay config is separate) | `system/slm/bolusguard.xml`, `system/slm/bolusguard-replay.xml`, `tools/make_secure_image_host.sh` |
| `mlockall` in pumpd, bolusguard and bgwatch, before the pump can be opened | `rt_qnx.cpp`, `bolusguard_main.cpp`, `pumpd_resmgr.cpp` |

Status of each item on real QNX: [docs/QNX-STATUS.md](docs/QNX-STATUS.md).

## Process split

    cgmfeed ──MsgSend(CGM)──┐
                            v
    dosectl ──MsgSend(cmd)──> bolusguard ──devctl──> pumpd (/dev/pump0) ── motor
     (untrusted, prio 30,    (prio 50, one thread,      (prio 55, dead-man,
      slm-restarted)          deadlines as pulses)        one writer only)
         │
         └──MsgSend(beat)──> bgwatch (prio 45): kills a frozen controller
                            ^
    bgconsole ──MsgSend(query/ack)

All safety logic is portable C++17 in `src/core/` with no OS calls (`supervisor_commands.cpp` judges commands, `supervisor_inputs.cpp` handles glucose, deadlines and deaths).
`src/platform/qnx/` is the QNX layer; `src/platform/host/` is a small Linux stand-in used only for
tests. The defects being re-created live in the controller (`src/core/controller.cpp`,
`parse_dose_text` in `src/core/scenario.cpp`), never in bolusguard.

## Console

`bgconsole` (SDL2) is a chart-recorder strip: glucose against the 70-180 band with the 30-minute
forecast, insulin below it (accepted boluses solid, refused ones struck through, suspended or stopped
periods hatched), and on the right every decision bolusguard made, in sentences. The acknowledge button
appears only when a stop or crash loop needs a person. Type is Fira Sans (SIL OFL), chosen for its
clear figures at small sizes: doses and glucose values are what a reader checks first.

| | |
|---|---|
| ![](docs/img/S12-real-hypo-suspend.png) | ![](docs/img/S07-crash-loop.png) |

## Build

See [BUILD.md](BUILD.md). Data and licences: [data/DATA.md](data/DATA.md).

## Not a medical device

A research prototype built on the non-commercial QNX Everywhere licence. Limits in `data/profiles/`
were derived mechanically from the recordings and are not clinical advice.

Code under Apache-2.0, copyright 2026 the bolusguard authors (`LICENSE`, `NOTICE`); Fira fonts under SIL OFL 1.1; stb headers public domain or MIT.
