# Hazard table

Written in the shape of an IEC 62304 / ISO 14971 risk table: hazard, cause in software, the
control bolusguard puts in place, where that control lives, and the test that shows it working.
This is a prototype on a non-commercial QNX licence, not a regulated device. The table records
design intent and evidence; it is not a safety claim.

Scenarios `Sxx` run in the simulator (`ctest -R sim/`) and again with the real processes
(`ctest -R e2e/`); S15 runs only with processes. Unit tests are in `tests/`; `test_probe_dosing.cpp` and
`test_probe_meals.cpp` hold the attempts to talk the supervisor into an unsafe dose.

**How a bolus declares food** (field `carbs_g`): grams; `0` for a pure correction; *undeclared*
(judged as a correction, so leaving the field empty can never switch the glucose projection off);
or an explicit *meal of uncounted size*. An uncounted meal is refused during a low suspend and below
80 mg/dL; its size is capped at 0.3 x the patient's daily dose, of which only a quarter is allowed at
80 mg/dL, rising linearly to the full cap at 150 mg/dL; it is judged as if it covers its own meal,
but only while that meal's carbs are still absorbing (180 min): after that its remaining insulin
counts against later boluses like any other.

| # | Hazard | Software cause (source) | Control | Mechanism (file) | Test |
|---|---|---|---|---|---|
| H1 | Bolus ten times the intended dose | Leading decimal point dropped, ".3" read as 3 (FDA Z-0591-2024, Class I) | Glucose after the bolus is projected from sensor glucose, insulin on board and declared carbs; refused if it would fall below 70 mg/dL. Undeclared carbs count as none. Single-bolus limit above that. | `eval_bolus` in `src/core/supervisor_commands.cpp`, rules `ProjectedLow`, `MaxBolus` | S01; `undeclared_carbs_10u_at_100_is_refused`, `undeclared_carbs_5u_at_75_is_refused` |
| H2 | Bolus ten times the intended dose | Comma decimal separator ignored, "1,1" read as 11 U (FDA Z-2016-2025) | As H1 | as H1 | S02 |
| H2b | Tenfold error on a bolus labelled "meal, carbs not counted" | ".3" sent as a 3 U uncounted meal (Z-0591-2024 class) | Graded uncounted-meal cap: about 1.5 U allowed at 85 mg/dL; a carb count is needed for more | `uncounted_meal_cap`, rule `MealUncountedCap` | S21; `uncounted_cap_is_real_and_graded` |
| H3 | Bolus or basal ten times too large | Digit duplicated on entry, "2" read as 22 (FDA Z-0132-2026) | Single-bolus and basal limits; the basal stays at the last accepted rate | `MaxBolus`, `MaxBasal` | S03, S17 |
| H4 | Wrong correction dose | Calculator uses a glucose value more than 10 minutes old (FDA Z-1553-2020) | Declared glucose must be recent, not stamped in the future, and match the reading the sensor was showing at that time | `BgInputStale`, `BgInputMismatch` | S04; `future_glucose_time_is_refused`, `glucose_between_readings_is_still_matched` |
| H5 | Insulin stacking | Calculator stops subtracting insulin on board (FDA Z-2164/2165-2020) | bolusguard keeps its own insulin-on-board ledger and recomputes calculator boluses independently | `IobMismatch`, `CalcDisagrees`, `BolusLedger` (`src/core/insulin.cpp`) | S05; `calculator_that_forgets_insulin_on_board_is_vetoed` |
| H6 | Same command acted on twice | Link interruption and retry. Related recall: Z-0347-2020, where a communication interruption after a bolus left insulin-on-board and bolus history wrong on the display | Per-session sequence numbers; anything not newer is refused; a repeated HELLO cannot reset the session; a reconnect is a new session | `DuplicateSeq`, `on_hello` (`supervisor_inputs.cpp`) | S06; `retransmitted_command_is_not_delivered_twice`, `repeated_hello_does_not_allow_replay` |
| H7 | Insulin suspended for hours, hyperglycaemia; or boluses from a failing controller | Controller crash loop (FDA Z-1609-2024, Class I) | Controller is a separate process. Death is seen at once (kernel disconnect pulse); last safe basal continues for `holdover_min`; slm restarts the controller, and bgwatch kills one that hangs; repeated deaths raise a crash-loop alarm and make the controller **basal only**: boluses are refused until a clinician acknowledges | `on_controller_died`, `CrashLoopBolus`, `src/apps/bgwatch_main.cpp`, `system/slm/bolusguard.xml` | S07; `repeated_deaths_are_called_a_crash_loop`, `crash_loop_refuses_boluses_until_ack` |
| H8 | More insulin delivered than authorised | Pump-side software or motor fault. Related recall: Z-0798-03 (Deltec Cozmo), where a software error could deliver a larger bolus than anticipated when programmed a particular way. S08 injects motor over-delivery as a stand-in | bolusguard compares the pump's delivery count with what it authorised and stops the pump past 0.2 U | `on_pump_status`, rule `PumpRunaway` | S08 (stopped within 0.44 U); `motor_delivering_more_than_authorised_is_stopped` |
| H9 | Pump refuses a bolus but it stays booked, hiding a later over-run | Busy motor, empty reservoir, motor not enabled | The bolus is booked only on the pump's acceptance; a refusal takes it out of insulin on board, the commanded total and the 24-hour total, rewrites the audit record and tells the controller "refused". Bolus-in-progress follows the pump's state, not the controller's liveness | `on_pump_result` (`supervisor.cpp`), `apply_actions` (`bolusguard_main.cpp`) | S19; `pump_refusal_takes_the_booking_back`, `phantom_insulin_cannot_hide_a_runaway` |
| H10 | Controller running but stuck | Hang, deadlock, starvation | Heartbeat deadline on a kernel timer pulse; holdover then latched stop with alarm | `on_tick`, `arm_deadline` (`msg_qnx.cpp`) | S09; `silent_controller_gets_holdover_then_stop` |
| H11 | Corrupt command acted on | Memory corruption, bad serialisation (Huckvale 2015: 91% of 46 apps lacked input validation) | Fixed-size integer messages with CRC-32 and range checks; three bad messages in 10 s stop delivery | `validate` (`src/core/wire.cpp`), `MalformedBurst` | S10; `any_flipped_bit_is_caught` |
| H12 | Dose computed without current glucose | Sensor lost | Sensor freshness deadline; calculated and uncounted-meal boluses refused, alarm raised. A correction (or undeclared bolus) with no sensor and no declared glucose is refused; with a declared glucose it is taken on trust but may not exceed what that glucose supports | `CgmStale`, `SensorLost`, `CalcDisagrees` | S11; `stale_sensor_raises_alarm_and_blocks_calculator`, `correction_without_any_glucose_is_refused`, `declared_glucose_without_sensor_bounds_the_correction` |
| H13 | Insulin given into a falling or low glucose | Controller ignores CGM | Low and predicted-low suspend (30-minute linear forecast). During a suspend only a meal with its grams counted may bolus, and the projection judges it; corrections, undeclared and uncounted-meal boluses are refused. Boluses refused at or below 70 mg/dL; uncounted meals refused under 80; the controller cannot resume | `evaluate_low_suspend`, `LowSuspendActive`, `GlucoseLow`, `MealBelowThreshold`, `ResumeRefused` | S12, S13 (real recordings); `uncounted_meal_refused_during_predicted_low_suspend` |
| H14 | Supervisor itself fails | bolusguard crash | Pump dead-man stops the motor if not refreshed within 1 s; slm restarts bolusguard, which rebuilds insulin on board from the pump's own bolus history | `PumpModel::advance`, `pumpd_resmgr.cpp` tick, `Supervisor::start` | S14; `pump_stops_itself_when_the_supervisor_goes_quiet`, `restarted_supervisor_rebuilds_insulin_on_board_from_the_pump` |
| H15 | Pump driver dies, delivery state unknown | pumpd crash | Delivery treated as stopped at once and alarmed: on QNX the kernel's `_PULSE_CODE_COIDDEATH` for the pump connection; on the host, the first failed refresh. The dead connection is closed and `/dev/pump0` reopened on every refresh until slm has restarted the driver; its counter becomes the new baseline; delivery stays stopped until a clinician acknowledges, and an acknowledgement is refused while no pump answers | `on_pump_lost`, `poll_pump` (`bolusguard_main.cpp`), `PC_SERVER_GONE` (`msg_qnx.cpp`) | S20, S22; `pump_driver_death_stops_delivery`, `no_resume_without_a_pump_then_recovery` |
| H16 | Something other than the supervisor drives the motor | Controller bug or compromise | Security policy: no channel-connect rule from `dosectl_t` to `pumpd_t`; `pump:command` permission checked in `io_open`; one writer at a time | `system/secpol/bolusguard.pol`, `io_open` (`pumpd_resmgr.cpp`) | S15 (host stand-in checks the executable; the QNX check has not run) |
| H17 | Many boluses add up | Repeated entries | Insulin-on-board cap, hourly cap, 24-hour cap, and the projection, which counts uncounted-meal insulin once its carbs are absorbing past it | `IobCap`, `HourlyCap`, `DailyCap`, `BolusLedger::matched_cu` | S16; `stacking_small_boluses_hits_the_hourly_cap`, `uncounted_meal_insulin_counts_once_its_carbs_are_absorbing` |
| H18 | Bolus while delivery is suspended | Controller suspended delivery and still sends a bolus | Refused | `ControllerSuspended` | `no_bolus_while_controller_suspended` |
| H19 | Supervisor refuses good doses, or holds basal too long | Limits too tight, sensor under-reading | Replay of 217 recorded boluses from 11 real pump recordings; only glucose-based refusals are allowed there (see below) | `bg-sim --sweep` | `sim/real-data-sweep`, S18 |
| H20 | Policy file wrong | "2,5" or "2.5" typed into a limit | Profile accepts whole numbers only, rejects unknown or duplicate keys and inconsistent limits; bolusguard will not start on a bad profile | `load_policy_text` (`src/core/policy.cpp`) | `profile_refuses_decimals_commas_and_junk` |

## What it costs on real data (`eval/sweep.json`)

11 ShanghaiT1DM pump recordings, 139,496 minutes, 217 recorded boluses. The dataset defines a CSII
bolus as insulin given before a meal and records no carbohydrate grams, so every recorded bolus is
replayed as a meal of uncounted size. That means the calculator and IOB-mismatch rules never fire
on this data; they are covered by scenarios S04, S05 and unit tests only.

- **71 of 217 boluses refused (32.7%)**, every one asking for a carb count or for glucose to recover:
  - 30 during a low suspend (12 with the sensor at or below 70 mg/dL, 18 during a predicted-low suspend),
  - 33 above the uncounted-meal cap (28 of them below 150 mg/dL, where the cap is graded down),
  - 7 where insulin still acting after its meal's carbs were absorbed projects a low,
  - 1 meal at 79 mg/dL (under 80).
  This is the cost of the uncounted-meal rules: without carb counts, bolusguard cannot tell a
  real 7 U meal bolus at 110 mg/dL from a tenfold entry error. A pump using it would ask for the carb
  count instead; the dataset has none, so the replay cannot show how many would then go through.
  An earlier, looser rule set refused 20 (9.2%).
- "Basal changes refused" is now 0 (it was 2): the record's "temporarily suspend" is replayed as a basal
  of 0 (it sits in the basal column and boluses follow it), so the controller no longer sends a Resume
  that bolusguard could refuse.
- **Basal held by low suspend for 19,052 minutes, 13.7% of all recorded time** (33% on 1002_1). The
  sensor read 70 mg/dL or less during 9,045 of those minutes; the rest are predicted lows and the
  30-minute minimum hold. The suspend time limit (120 min) fired repeatedly on recordings that sit at
  the sensor floor (40 mg/dL) for hours. Capillary glucose in this dataset was often higher than the
  sensor, so part of this time is likely sensor under-reading. Not tuned away; it is the price of the
  current thresholds on this data.

## Residual risks (known and not controlled)

- **A tenfold error that is still a safe-looking dose passes.** In S02, "0,1" read as 1 U at 164 mg/dL is
  accepted, because 1 U at that glucose breaks no limit. Only the user interface can catch this (for
  example by showing the parsed amount back in large type before sending).
- **A wrong carb claim.** A controller that claims 200 g, or "meal of uncounted size", for a correction is
  believed, within the hard limits and the 80 mg/dL meal threshold. bolusguard cannot see food.
- **No sensor and no glucose declared.** A meal bolus with grams declared is then judged by the hard limits
  only (for example 10 U at an unknown glucose is accepted); corrections, uncounted meals and calculated
  boluses are refused.
- **A declared glucose with the sensor down is taken on trust**: a correction may not exceed what that
  value supports, but bolusguard cannot check the value itself.
- **A declared glucose newer than bolusguard's own latest reading** (the sensor feed has not delivered it
  yet) can only be age-checked, not matched. Found by the e2e run of S18 at 3000x speed.
- **Sensor error.** bolusguard treats the sensor as truth (see the basal-hold cost above).
- **The pump obeying stop.** If the motor ignores a stop command, software cannot help. A real device needs
  an independent hardware cut-off.
- **Insulin on board after a cancelled bolus** is counted in full (more refusals, not fewer).
- **A heartbeat with sequence number 0xFFFFFFFF** locks its own session out until the controller restarts
  (denial of service, not unsafe).
- **Host test stand-in**: the Linux runs have no priority inheritance, no kernel-enforced security types and
  no real-time scheduling. QNX behaviour is unverified until the SDK runs (see `docs/QNX-STATUS.md`).
