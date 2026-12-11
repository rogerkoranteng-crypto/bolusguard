// Probes of the uncounted-meal rules: predicted-low suspend, the graded cap, carb absorption,
// corrections without glucose and resuming without a pump.
#include "harness.h"

namespace {
Policy no_suspend() {
    // Moves the suspend thresholds out of the way so a test reaches the rule it is about.
    Policy p;
    p.suspend_at_mgdl = 50;
    p.predicted_suspend_mgdl = 50;
    p.resume_at_mgdl = 90;
    return p;
}
}  // namespace

// N-B1: probe N5, glucose 130 -> 115 -> 100 -> 90, bolusguard suspends for predicted low, then a
// 10 U uncounted meal at 90 must be refused. A meal with grams counted is judged by the projection.
TEST(uncounted_meal_refused_during_predicted_low_suspend) {
    Rig r;
    r.basal(80);
    r.glucose_series({130, 115, 100});
    r.cgm(90);
    CHECK(r.g.mode() == Mode::LowSuspend);
    CHECK(r.bolus(1000, kCarbsUncountedMeal).rule == Rule::LowSuspendActive);
    CHECK(r.bolus(1000, kCarbsUndeclared).rule == Rule::LowSuspendActive);
    CHECK(r.bolus(1000, 0).rule == Rule::LowSuspendActive);
    const Outcome counted = r.bolus(1000, 40);  // 40 g cannot carry 10 U from 90 mg/dL
    CHECK(counted.verdict == Verdict::Veto);
    CHECK(counted.rule == Rule::ProjectedLow);
    CHECK(!r.saw(PumpOp::Bolus));
}

// N-H1: probes N1 (10 U uncounted at 80) and N2 (".3" sent as 3 U uncounted at 85).
TEST(uncounted_cap_is_real_and_graded) {
    Rig r(no_suspend());
    r.cgm(80);
    CHECK(r.bolus(1000, kCarbsUncountedMeal).rule == Rule::MealUncountedCap);
    r.pass(15);
    r.cgm(85);
    CHECK(r.bolus(300, kCarbsUncountedMeal).rule == Rule::MealUncountedCap);  // decimal slip
    CHECK(r.bolus(120, kCarbsUncountedMeal).verdict == Verdict::Accept);     // 1.2 U fits at 85
    r.pump(PumpStatus{true, true, 0, 0, 1200, false});
    r.pass(15);
    r.cgm(200);
    CHECK(r.bolus(500, kCarbsUncountedMeal).verdict == Verdict::Accept);  // full 5 U cap from 150
}

TEST(meal_threshold_still_applies) {
    Rig r(no_suspend());
    r.cgm(76);
    CHECK(r.bolus(100, kCarbsUncountedMeal).rule == Rule::MealBelowThreshold);
}

// N-H2: probe N3, 10 U uncounted meal at 160, then 10 min later a 1.5 U correction at 160.
TEST(uncounted_meal_insulin_counts_once_its_carbs_are_absorbing) {
    Policy p = no_suspend();
    p.max_uncounted_meal_cu = 1000;
    p.isf_mgdl_per_u = 50;
    Rig r(p);
    r.cgm(160);
    CHECK(r.bolus(1000, kCarbsUncountedMeal).verdict == Verdict::Accept);
    r.pump(PumpStatus{true, true, 0, 0, 10000, false});
    r.pass(10);
    CHECK(r.bolus(150, 0).rule == Rule::ProjectedLow);
}

TEST(matched_share_expires_with_carb_absorption) {
    BolusLedger l;
    l.configure(360, 150);
    l.add(0, 1000);
    CHECK(l.matched_cu(0, 180) == 1000);
    const int32_t at90 = l.matched_cu(90 * 60000, 180);
    CHECK(at90 <= 500 && at90 > 400);           // half the carbs left
    CHECK(l.matched_cu(180 * 60000, 180) == 0);  // carbs gone: the tail is unmatched
    CHECK(l.iob_cu(180 * 60000) > 200);          // while insulin is still acting
}

// N-H3: probe N6 (no sensor, undeclared, no glucose) and N7 (no sensor, declared 300 "now").
TEST(correction_without_any_glucose_is_refused) {
    Rig r;
    r.cgm(150);
    r.pass(40);
    CHECK(r.g.alarms() & AL_SENSOR_LOST);
    CHECK(r.bolus(1000, kCarbsUndeclared).rule == Rule::CgmStale);
    CHECK(r.bolus(200, 0).rule == Rule::CgmStale);
}

TEST(declared_glucose_without_sensor_bounds_the_correction) {
    Policy p;
    p.isf_mgdl_per_u = 50;
    Rig r(p);
    r.cgm(150);
    r.pass(40);
    auto with_bg = [&](int32_t cu) {
        CommandMsg m = r.cmd(CmdKind::Bolus, cu);
        m.carbs_g = 0;
        m.bg_mgdl = 300;
        m.bg_time_ms = r.t;
        return r.send(m);
    };
    CHECK(with_bg(800).rule == Rule::CalcDisagrees);  // 300 supports about 3.8 U
    CHECK(with_bg(380).verdict == Verdict::Accept);   // taken on trust, within what 300 supports
}

// N-H4: probe N11, after pump loss an acknowledgement must not resume delivery without a pump;
// once the restarted driver answers, the stop can be acknowledged and its counter is the new base.
TEST(no_resume_without_a_pump_then_recovery) {
    Rig r;
    r.cgm(200);
    r.basal(80);
    r.pump(PumpStatus{true, true, 80, 0, 50000, false});
    r.g.on_pump_lost(r.clk());
    r.g.on_ack(r.clk());
    r.drain();
    CHECK(r.g.mode() == Mode::Stopped);
    CHECK(r.bolus(100, 30).rule == Rule::DeliveryLocked);
    r.pump(PumpStatus{true, true, 0, 0, 0, false});  // restarted pumpd: counter from zero
    CHECK(r.g.mode() == Mode::Stopped);              // still needs a person
    CHECK(r.g.commanded_total_mu() == 0);
    r.g.on_ack(r.clk());
    r.drain();
    CHECK(r.g.mode() == Mode::Running);
    CHECK(r.last_basal_is(80));
}
