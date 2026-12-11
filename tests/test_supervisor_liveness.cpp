// Sensor, suspend, controller liveness, pump and restart behaviour.
#include "harness.h"
TEST(stale_sensor_raises_alarm_and_blocks_calculator) {
    Rig r;
    r.cgm(140);
    r.pass(40);
    CHECK(r.g.alarms() & AL_SENSOR_LOST);
    CommandMsg m = r.cmd(CmdKind::Bolus, 100, BolusSource::Calculator);
    m.carbs_g = 0;
    m.bg_mgdl = 140;
    m.bg_time_ms = r.t - 40 * kMin;
    m.declared_iob_cu = 0;
    CHECK(r.send(m).rule == Rule::CgmStale);
    // Without a sensor an uncounted meal is refused; a meal with its carbs counted is still
    // possible within the hard limits (residual risk, docs/HAZARDS.md).
    CHECK(r.bolus(200, kCarbsUncountedMeal).rule == Rule::CgmStale);
    CHECK(r.bolus(200, 40).verdict == Verdict::Accept);
    r.cgm(150);
    CHECK(!(r.g.alarms() & AL_SENSOR_LOST));
}

TEST(low_glucose_suspends_basal_and_recovery_resumes_it) {
    Rig r;
    r.basal(100);
    r.glucose_series({120, 100});
    r.cgm(66);
    CHECK(r.g.mode() == Mode::LowSuspend);
    CHECK(r.last_basal_is(0));
    CHECK(r.saw(PumpOp::Stop));
    // Controller cannot override the suspend.
    CHECK(r.send(r.cmd(CmdKind::Resume, 0)).rule == Rule::ResumeRefused);
    r.pass(15);
    r.glucose_series({80, 95, 104, 110});
    CHECK(r.g.mode() == Mode::Running);
    CHECK(r.last_basal_is(100));
}

TEST(falling_glucose_suspends_before_it_is_low) {
    Rig r;
    r.basal(100);
    r.glucose_series({170, 140});
    r.cgm(112);  // -2 mg/dL/min: about 52 in 30 minutes
    CHECK(r.g.mode() == Mode::LowSuspend);
    CHECK(r.g.predicted_mgdl() <= 80);
}

TEST(suspend_ends_after_the_maximum_and_alarms) {
    Rig r;
    r.basal(100);
    for (int i = 0; i < 9; ++i) r.glucose_series({40});  // sensor stuck at its floor
    CHECK(r.has_event(EventKind::Delivery, Rule::SuspendTooLong));
    CHECK(r.g.alarms() & AL_SUSPEND_LONG);
    CHECK(r.last_basal_is(100));
}

TEST(silent_controller_gets_holdover_then_stop) {
    Policy p;
    p.holdover_min = 30;
    Rig r(p);
    r.cgm(150);
    r.basal(90);
    r.pass(3, false);  // 300 ms without heartbeat: still fine
    CHECK(r.g.mode() == Mode::Running);
    r.pass(20, false);  // 2 s: deadline missed
    CHECK(r.g.mode() == Mode::Holdover);
    CHECK(r.g.effective_basal_cuh() == 90);  // last safe basal continues
    CHECK(r.bolus(100, kCarbsUncountedMeal).verdict == Verdict::Reject);
    r.pass(30, false);
    CHECK(r.g.mode() == Mode::Stopped);
    CHECK(r.g.effective_basal_cuh() == 0);
    CHECK(r.has_event(EventKind::Delivery, Rule::HoldoverExpired));
    // A restarted controller does not clear a latched stop; a clinician does.
    r.session = 0xabc002;
    r.hello();
    CHECK(r.g.mode() == Mode::Stopped);
    r.g.on_ack(r.clk());
    r.drain();
    CHECK(r.g.mode() == Mode::Running);
    CHECK(r.last_basal_is(90));
}

TEST(controller_death_then_restart_restores_trust) {
    Rig r;
    r.cgm(150);
    r.basal(70);
    r.g.on_controller_died(r.clk());
    r.drain();
    CHECK(r.g.mode() == Mode::Holdover);
    CHECK(r.g.alarms() & AL_CONTROLLER_LOST);
    r.session = 0xabc010;
    r.hello();
    CHECK(r.g.mode() == Mode::Running);
    CHECK(!(r.g.alarms() & AL_CONTROLLER_LOST));
}

TEST(repeated_deaths_are_called_a_crash_loop) {
    Rig r;
    r.basal(70);
    for (int i = 0; i < 3; ++i) {
        r.g.on_controller_died(r.clk());
        r.w += 500;
        r.session++;
        r.hello();
    }
    CHECK(r.g.alarms() & AL_CRASH_LOOP);
    CHECK(r.g.effective_basal_cuh() == 70);  // basal kept running throughout
}

TEST(motor_delivering_more_than_authorised_is_stopped) {
    Rig r;
    r.cgm(200);
    r.basal(0);
    CHECK(r.bolus(200, kCarbsUncountedMeal).verdict == Verdict::Accept);
    r.pump(PumpStatus{true, true, 0, 100, 1000, false});   // 1 U of 2 U, fine
    CHECK(r.g.mode() == Mode::Running);
    r.pump(PumpStatus{true, true, 0, 50, 3000, false});    // 3 U out, only 2 U authorised
    CHECK(r.g.mode() == Mode::Stopped);
    CHECK(r.has_event(EventKind::Alarm, Rule::PumpRunaway));
    CHECK(r.saw(PumpOp::Stop));
}

TEST(pump_that_stopped_itself_latches_and_alarms) {
    // bolusguard was starved long enough for the pump's dead-man (or stall watchdog) to stop the
    // motor. When it runs again it must not carry on as if basal were flowing.
    Rig r;
    r.cgm(150);
    r.basal(100);
    CHECK(r.g.mode() == Mode::Running);
    r.pump(PumpStatus{true, false, 0, 0, 0, true});
    CHECK(r.g.mode() == Mode::Stopped);
    CHECK(r.has_event(EventKind::Alarm, Rule::PumpDeadman));
    CHECK(r.g.alarms() & AL_PUMP_FAULT);
    r.pump(PumpStatus{true, false, 0, 0, 0, true});  // still tripped: no second alarm storm
    r.g.on_ack(r.clk());
    CHECK(r.g.mode() != Mode::Stopped);
    r.pump(PumpStatus{true, true, 100, 0, 0, false});
    CHECK(r.g.mode() != Mode::Stopped);
}

TEST(unreachable_pump_latches_stop) {
    Rig r;
    PumpStatus s;
    s.valid = false;
    r.pump(s);
    CHECK(r.g.mode() == Mode::Stopped);
}

TEST(basal_above_limit_keeps_the_current_rate) {
    Rig r;
    r.basal(50);
    CHECK(r.basal(500).rule == Rule::MaxBasal);
    CHECK(r.last_basal_is(50));
}

TEST(restarted_supervisor_rebuilds_insulin_on_board_from_the_pump) {
    Policy p;
    Supervisor g(p);
    const int64_t now = 20 * 60 * kMin;
    BolusRecord hist[2] = {{now - 60 * kMin, 600}, {now - 10 * 60 * kMin, 800}};
    PumpStatus ps;
    ps.valid = true;
    ps.delivered_total_mu = 123456;
    ps.deadman_tripped = true;
    g.start(Clock{now, 1000}, ps, hist, 2, true);
    CHECK(g.iob_cu(now) > 300 && g.iob_cu(now) < 600);  // only the recent dose counts
    CHECK(g.commanded_total_mu() == 123456);
    AuditEvent ev[8];
    const int n = g.events_since(0, ev, 8);
    bool restarted = false, deadman = false;
    for (int i = 0; i < n; ++i) {
        restarted |= ev[i].rule == static_cast<uint16_t>(Rule::SupervisorRestarted);
        deadman |= ev[i].rule == static_cast<uint16_t>(Rule::PumpDeadman);
    }
    CHECK(restarted && deadman);
}

TEST(deadlines_cover_heartbeat_and_sensor) {
    Rig r;
    r.cgm(150);
    const Deadlines d = r.g.next_deadlines();
    CHECK(d.wall_ms > r.w && d.wall_ms <= r.w + r.p.heartbeat_deadline_ms + 1);
    CHECK(d.therapy_ms > r.t);
}

TEST(audit_ring_keeps_the_newest_events) {
    Rig r;
    r.cgm(200);
    for (int i = 0; i < 700; ++i) r.basal(50 + (i % 10));
    AuditEvent ev[600];
    const int n = r.g.events_since(0, ev, 600);
    CHECK(n == 512);
    CHECK(ev[n - 1].id == r.g.last_event_id());
}

TEST(units_are_written_unambiguously) {
    char b[24];
    format_units(30, b, sizeof b);
    CHECK(std::strcmp(b, "0.3 U") == 0);
    format_units(2000, b, sizeof b);
    CHECK(std::strcmp(b, "20 U") == 0);
    format_units(125, b, sizeof b);
    CHECK(std::strcmp(b, "1.25 U") == 0);
    format_units(5, b, sizeof b);
    CHECK(std::strcmp(b, "0.05 U") == 0);
}
