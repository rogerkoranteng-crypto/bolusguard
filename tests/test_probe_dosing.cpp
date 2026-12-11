// Attacks on the dose rules found by probing the supervisor: undeclared carbs, pump refusals, replayed
// hellos, crash loops, pump-driver death and glucose timing. One test per probe.
#include "harness.h"

// B1: leaving carbs undeclared must not switch the projection off.
TEST(undeclared_carbs_10u_at_100_is_refused) {
    Rig r;
    r.cgm(100);
    const Outcome o = r.bolus(1000, kCarbsUndeclared);
    CHECK(o.verdict == Verdict::Veto);
    CHECK(o.rule == Rule::ProjectedLow);
    CHECK(!r.saw(PumpOp::Bolus));
}

TEST(undeclared_carbs_5u_at_75_is_refused) {
    Rig r;
    r.cgm(75);
    CHECK(r.bolus(500, kCarbsUndeclared).verdict == Verdict::Veto);  // the suspend rule gets there first
    Policy p;
    p.predicted_suspend_mgdl = 60;  // with suspend out of the way, the projection itself refuses
    p.suspend_at_mgdl = 60;
    p.resume_at_mgdl = 90;
    Rig q(p);
    q.cgm(75);
    CHECK(q.bolus(500, kCarbsUndeclared).rule == Rule::ProjectedLow);
}

TEST(uncounted_meal_needs_safe_glucose_and_cap) {
    Policy p;
    p.max_uncounted_meal_cu = 600;
    Rig r(p);
    r.cgm(78);
    CHECK(r.bolus(300, kCarbsUncountedMeal).rule == Rule::LowSuspendActive);  // 78 predicts low: suspended
    r.pass(30);
    r.cgm(160);
    CHECK(r.bolus(800, kCarbsUncountedMeal).rule == Rule::MealUncountedCap);
    CHECK(r.bolus(400, kCarbsUncountedMeal).verdict == Verdict::Accept);
}

TEST(uncounted_meal_on_top_of_correction_insulin_is_refused) {
    Policy p;
    p.isf_mgdl_per_u = 50;
    Rig r(p);
    r.cgm(150);
    CHECK(r.bolus(150, 0).verdict == Verdict::Accept);  // a correction: insulin with no food
    r.pump(PumpStatus{true, true, 0, 0, 1500, false});
    r.pass(15);
    r.cgm(140);
    // ~1.5 U unmatched x 50 mg/dL/U: 140 - 75 < 70 even if the new bolus exactly covers its meal
    CHECK(r.bolus(300, kCarbsUncountedMeal).rule == Rule::ProjectedLow);
}

// B5: a bolus the pump refuses is not booked and is reported as refused.
TEST(pump_refusal_takes_the_booking_back) {
    Rig r;
    r.cgm(200);
    const int64_t before = r.g.commanded_total_mu();
    const Outcome o = r.bolus(200, kCarbsUncountedMeal);
    CHECK(o.verdict == Verdict::Accept);
    CHECK(r.g.iob_cu(r.t) == 200);
    Outcome refusal;
    CHECK(r.g.on_pump_result(PumpOp::Bolus, 200, 16 /*EBUSY*/, r.clk(), &refusal));
    CHECK(refusal.verdict == Verdict::Veto);
    CHECK(refusal.rule == Rule::PumpRefused);
    CHECK(r.g.iob_cu(r.t) == 0);
    CHECK(r.g.commanded_total_mu() == before);
    // The audit record now says refused, not delivering.
    AuditEvent ev[64];
    const int n = r.g.events_since(0, ev, 64);
    bool accepted = false, refused = false;
    for (int i = 0; i < n; ++i) {
        accepted |= ev[i].kind == static_cast<uint16_t>(EventKind::Accept) && ev[i].cmd_kind == 1;
        refused |= ev[i].rule == static_cast<uint16_t>(Rule::PumpRefused);
    }
    CHECK(!accepted && refused);
}

TEST(phantom_insulin_cannot_hide_a_runaway) {
    Rig r;
    r.cgm(220);
    r.basal(0);
    r.bolus(200, kCarbsUncountedMeal);
    r.g.on_pump_result(PumpOp::Bolus, 200, 0, r.clk(), nullptr);
    r.pump(PumpStatus{true, true, 0, 150, 500, false});  // pump still delivering
    // Controller dies and comes back with a new session while the motor is still running.
    r.g.on_controller_died(r.clk());
    r.session = 0xabc777;
    r.hello();
    CHECK(r.bolus(200, kCarbsUncountedMeal).rule == Rule::BolusInProgress);  // pump state, not controller liveness
    // Even if a second bolus had been booked and then refused, a later over-run is caught:
    r.pump(PumpStatus{true, true, 0, 0, 2000, false});
    r.pump(PumpStatus{true, true, 0, 0, 4300, false});  // 2.3 U more than the 2 U authorised
    CHECK(r.g.mode() == Mode::Stopped);
}

// H2: a repeated HELLO cannot reset the sequence number of the active session.
TEST(repeated_hello_does_not_allow_replay) {
    Rig r;
    CommandMsg m = r.cmd(CmdKind::SetBasal, 60);
    r.seq = 499;
    seal(m.h, MT_COMMAND, ++r.seq, sizeof m);  // seq 500
    CHECK(r.g.on_command(&m, sizeof m, r.clk()).verdict == Verdict::Accept);
    HelloMsg h{};
    h.session = r.session;
    seal(h.h, MT_HELLO, 1, sizeof h);
    r.g.on_hello(&h, sizeof h, r.clk());
    const Outcome again = r.g.on_command(&m, sizeof m, r.clk());
    CHECK(again.rule == Rule::DuplicateSeq);
}

// H3: a crash-looping controller keeps basal but loses bolus authority until acknowledged.
TEST(crash_loop_refuses_boluses_until_ack) {
    Rig r;
    r.cgm(200);
    r.basal(70);
    for (int i = 0; i < 5; ++i) {
        r.g.on_controller_died(r.clk());
        r.w += 1000;
        r.session += 1;
        r.hello();
    }
    CHECK(r.g.alarms() & AL_CRASH_LOOP);
    CHECK(r.g.effective_basal_cuh() == 70);
    CHECK(r.bolus(200, kCarbsUncountedMeal).rule == Rule::CrashLoopBolus);
    r.g.on_ack(r.clk());
    r.drain();
    CHECK(r.bolus(200, kCarbsUncountedMeal).verdict == Verdict::Accept);
}

// H7: losing the pump driver stops delivery at once and alarms.
TEST(pump_driver_death_stops_delivery) {
    Rig r;
    r.basal(80);
    r.g.on_pump_lost(r.clk());
    r.drain();
    CHECK(r.g.mode() == Mode::Stopped);
    CHECK(r.g.alarms() & AL_PUMP_FAULT);
    CHECK(r.saw(PumpOp::Stop));
}

// LOW items.
TEST(future_glucose_time_is_refused) {
    Rig r;
    r.cgm(200);
    CommandMsg m = r.cmd(CmdKind::Bolus, 100, BolusSource::Calculator);
    m.carbs_g = 0;
    m.bg_mgdl = 200;
    m.bg_time_ms = r.t + 30 * kMin;
    m.declared_iob_cu = 0;
    CHECK(r.send(m).rule == Rule::BgInputStale);
}

TEST(glucose_between_readings_is_still_matched) {
    Rig r;
    r.cgm(150);
    const int64_t between = r.t + 7 * kMin;
    r.pass(15);
    r.cgm(160);
    CommandMsg m = r.cmd(CmdKind::Bolus, 100, BolusSource::Calculator);
    m.carbs_g = 0;
    m.bg_mgdl = 260;            // controller claims 260
    m.bg_time_ms = between;     // between the 150 and 160 readings: the sensor was showing 150
    m.declared_iob_cu = 0;
    CHECK(r.send(m).rule == Rule::BgInputMismatch);
}

TEST(no_bolus_while_controller_suspended) {
    Rig r;
    r.cgm(200);
    r.send(r.cmd(CmdKind::Suspend, 0));
    CHECK(r.bolus(200, kCarbsUncountedMeal).rule == Rule::ControllerSuspended);
}
