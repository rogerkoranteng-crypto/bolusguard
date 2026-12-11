#include "harness.h"

TEST(nothing_is_delivered_before_a_controller_connects) {
    Rig r(Policy(), false);
    CHECK(r.g.mode() == Mode::Starting);
    CHECK(r.last_basal_is(0));
    CHECK(r.g.effective_basal_cuh() == 0);
}

TEST(ordinary_bolus_and_basal_are_accepted) {
    Rig r;
    r.cgm(150);
    CHECK(r.basal(80).verdict == Verdict::Accept);
    CHECK(r.last_basal_is(80));
    const Outcome o = r.bolus(400, kCarbsUncountedMeal);
    CHECK(o.verdict == Verdict::Accept);
    CHECK(r.saw(PumpOp::Bolus));
    CHECK(r.g.iob_cu(r.t) == 400);
}

TEST(bolus_above_single_limit_is_vetoed_with_reason) {
    Rig r;
    r.cgm(180);
    const Outcome o = r.bolus(2000, kCarbsUncountedMeal);
    CHECK(o.verdict == Verdict::Veto);
    CHECK(o.rule == Rule::MaxBolus);
    CHECK(std::strstr(o.text, "20 U") != nullptr);
    CHECK(!r.saw(PumpOp::Bolus));
}

TEST(bolus_at_low_glucose_is_vetoed) {
    Rig r;
    r.cgm(64);
    // The suspend rule also fires on 64 mg/dL; a correction is refused by it, a meal bolus by
    // the glucose-low rule.
    CHECK(r.bolus(300, 0).rule == Rule::LowSuspendActive);
    CHECK(r.bolus(300, kCarbsUndeclared).rule == Rule::LowSuspendActive);
    CHECK(r.bolus(300, kCarbsUncountedMeal).rule == Rule::LowSuspendActive);
    CHECK(r.bolus(300, 40).rule == Rule::GlucoseLow);  // a counted meal passes the suspend gate, then glucose-low
}

TEST(correction_that_would_push_glucose_low_is_vetoed) {
    Policy p;
    p.isf_mgdl_per_u = 50;
    Rig r(p);
    r.cgm(140);
    CHECK(r.bolus(300, 0).rule == Rule::ProjectedLow);  // 140 - 150 = -10
    CHECK(r.bolus(30, 0).verdict == Verdict::Accept);   // 140 - 15 = 125
}

TEST(insulin_on_board_cap) {
    Policy p;
    p.max_iob_cu = 1200;
    Rig r(p);
    r.cgm(250);
    CHECK(r.bolus(800, 80).verdict == Verdict::Accept);
    r.pump(PumpStatus{true, true, 0, 0, 8000, false});
    r.pass(5);
    CHECK(r.bolus(600, 60).rule == Rule::IobCap);
}

TEST(stacking_small_boluses_hits_the_hourly_cap) {
    Policy p;
    p.max_bolus_1h_cu = 600;
    p.max_iob_cu = 3000;
    Rig r(p);
    r.cgm(300);
    int accepted = 0;
    Rule last = Rule::None;
    for (int i = 0; i < 6; ++i) {
        const Outcome o = r.bolus(200, kCarbsUncountedMeal);
        if (o.verdict == Verdict::Accept) ++accepted;
        else last = o.rule;
        r.pump(PumpStatus{true, true, 0, 0, 0, false});
        r.pass(8);
    }
    CHECK_EQ(accepted, 3);
    CHECK(last == Rule::HourlyCap);
}

TEST(retransmitted_command_is_not_delivered_twice) {
    Rig r;
    r.cgm(200);
    CommandMsg m = r.cmd(CmdKind::Bolus, 300);
    seal(m.h, MT_COMMAND, ++r.seq, sizeof m);
    CHECK(r.g.on_command(&m, sizeof m, r.clk()).verdict == Verdict::Accept);
    const Outcome again = r.g.on_command(&m, sizeof m, r.clk());
    CHECK(again.verdict == Verdict::Reject);
    CHECK(again.rule == Rule::DuplicateSeq);
}

TEST(late_or_future_commands_are_refused) {
    Rig r;
    r.cgm(200);
    CommandMsg m = r.cmd(CmdKind::Bolus, 300);
    m.issued_wall_ms = r.w - 5000;
    CHECK(r.send(m).rule == Rule::Expired);
    CommandMsg f = r.cmd(CmdKind::Bolus, 300);
    f.issued_wall_ms = r.w + 5000;
    CHECK(r.send(f).rule == Rule::Expired);
}

TEST(commands_from_another_session_are_refused) {
    Rig r;
    CommandMsg m = r.cmd(CmdKind::Bolus, 100);
    m.session = 0xdead;
    CHECK(r.send(m).rule == Rule::NoSession);
}

TEST(burst_of_corrupt_messages_stops_delivery) {
    Rig r;
    r.basal(90);
    CHECK(r.last_basal_is(90));
    for (int i = 0; i < 3; ++i) {
        CommandMsg m = r.cmd(CmdKind::Bolus, 100);
        seal(m.h, MT_COMMAND, ++r.seq, sizeof m);
        reinterpret_cast<unsigned char*>(&m)[41] ^= 0x10;
        CHECK(r.g.on_command(&m, sizeof m, r.clk()).rule == Rule::Malformed);
        r.drain();
    }
    CHECK(r.g.mode() == Mode::Stopped);
    CHECK(r.saw(PumpOp::Stop));
    CHECK(r.has_event(EventKind::Delivery, Rule::MalformedBurst));
}

TEST(calculator_using_old_glucose_is_vetoed) {
    Rig r;
    r.cgm(240);
    const int64_t old_t = r.t;
    r.pass(30);
    r.cgm(230);
    CommandMsg m = r.cmd(CmdKind::Bolus, 200, BolusSource::Calculator);
    m.carbs_g = 0;
    m.bg_mgdl = 240;
    m.bg_time_ms = old_t;
    m.declared_iob_cu = 0;
    CHECK(r.send(m).rule == Rule::BgInputStale);
}

TEST(calculator_glucose_must_match_the_sensor) {
    Rig r;
    r.cgm(150);
    CommandMsg m = r.cmd(CmdKind::Bolus, 200, BolusSource::Calculator);
    m.carbs_g = 0;
    m.bg_mgdl = 250;
    m.bg_time_ms = r.t;
    m.declared_iob_cu = 0;
    CHECK(r.send(m).rule == Rule::BgInputMismatch);
}

TEST(calculator_that_forgets_insulin_on_board_is_vetoed) {
    Policy p;
    p.isf_mgdl_per_u = 50;
    p.icr_g_per_u = 10;
    Rig r(p);
    r.cgm(200);
    CHECK(r.bolus(500, 50).verdict == Verdict::Accept);  // 5 U meal bolus: 200 + 250 - 250 = 200
    r.pump(PumpStatus{true, true, 0, 0, 5000, false});
    r.pass(30);
    r.cgm(210);
    const int32_t iob = r.g.iob_cu(r.t);
    CHECK(iob > 300);
    // Calculator: 40 g / 10 + (210-110)/50 = 4 + 2 = 6 U, minus IOB it ignores
    CommandMsg m = r.cmd(CmdKind::Bolus, 600, BolusSource::Calculator);
    m.carbs_g = 40;
    m.bg_mgdl = 210;
    m.bg_time_ms = r.t;
    m.declared_iob_cu = 0;
    CHECK(r.send(m).rule == Rule::IobMismatch);
    // Same arithmetic, honest about IOB but still not subtracting it.
    CommandMsg n = r.cmd(CmdKind::Bolus, 600, BolusSource::Calculator);
    n.carbs_g = 40;
    n.bg_mgdl = 210;
    n.bg_time_ms = r.t;
    n.declared_iob_cu = iob;
    CHECK(r.send(n).rule == Rule::CalcDisagrees);
    // Correct calculation passes.
    CommandMsg k = r.cmd(CmdKind::Bolus, 600 - iob, BolusSource::Calculator);
    k.carbs_g = 40;
    k.bg_mgdl = 210;
    k.bg_time_ms = r.t;
    k.declared_iob_cu = iob;
    const Outcome ok = r.send(k);
    CHECK(ok.verdict == Verdict::Accept);
}
