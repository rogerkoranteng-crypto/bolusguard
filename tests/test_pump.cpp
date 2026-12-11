#include "pump_model.h"
#include "expect.h"

using namespace bg;

namespace {
Clock at(int64_t therapy_ms, int64_t wall_ms) { return Clock{therapy_ms, wall_ms}; }
}

TEST(pump_delivers_basal_and_bolus_at_its_speed) {
    PumpModel p;
    p.reset(at(0, 0));
    CHECK(p.set_basal(100, at(0, 0)) == PumpErr::Ok);
    CHECK(p.bolus(300, at(0, 0)) == PumpErr::Ok);
    p.keepalive(at(60000, 100));   // 1 min: 1.5 U bolus + 1/60 U basal
    CHECK(p.status().bolus_remaining_cu == 150);
    CHECK(p.bolus(100, at(60000, 100)) == PumpErr::Busy);
    p.keepalive(at(3600000, 200));
    const PumpStatus s = p.status();
    CHECK_EQ(s.bolus_remaining_cu, 0);
    CHECK_EQ(s.delivered_total_mu, 3000 + 1000);
}

TEST(pump_refuses_impossible_commands) {
    PumpModel p;
    p.reset(at(0, 0));
    CHECK(p.bolus(100, at(0, 0)) == PumpErr::Invalid);  // motor not enabled yet
    p.set_basal(0, at(0, 0));
    CHECK(p.bolus(5000, at(0, 0)) == PumpErr::Invalid);  // above the hardware limit
    CHECK(p.set_basal(-1, at(0, 0)) == PumpErr::Invalid);
}

TEST(pump_stops_itself_when_the_supervisor_goes_quiet) {
    PumpModel p;
    p.reset(at(0, 0));
    p.set_basal(100, at(0, 0));
    p.bolus(1000, at(0, 0));
    p.advance(at(60000, 900));
    CHECK(p.status().running);
    p.advance(at(120000, 1200));  // 1.2 s without a keepalive
    const PumpStatus s = p.status();
    CHECK(!s.running);
    CHECK(s.deadman_tripped);
    CHECK_EQ(s.bolus_remaining_cu, 0);
    const int64_t d = s.delivered_total_mu;
    p.advance(at(3600000, 5000));
    CHECK_EQ(p.status().delivered_total_mu, d);
    CHECK(p.set_basal(100, at(3600000, 5000)) == PumpErr::Ok);  // supervisor back
    CHECK(!p.status().deadman_tripped);
}

TEST(overdelivering_motor_shows_on_the_encoder) {
    PumpModel p;
    p.reset(at(0, 0));
    p.set_basal(0, at(0, 0));
    p.set_overdelivery_pct(200);
    p.bolus(100, at(0, 0));
    p.keepalive(at(120000, 100));
    CHECK_EQ(p.counted_mu(), 1000);
    CHECK_EQ(p.status().delivered_total_mu, 2000);
}

TEST(pump_remembers_recent_boluses) {
    PumpModel p;
    p.reset(at(0, 0));
    p.set_basal(0, at(0, 0));
    p.bolus(200, at(0, 0));
    p.keepalive(at(600000, 100));
    p.bolus(300, at(600000, 100));
    p.stop(at(630000, 150));  // stopped after 0.75 U
    BolusRecord h[8];
    const int n = p.history(h, 8);
    CHECK_EQ(n, 2);
    CHECK_EQ(h[0].cu, 200);
    CHECK_EQ(h[1].cu, 75);
}

TEST(stall_watchdog_trip_stops_the_motor_and_latches) {
    PumpModel p;
    p.reset(at(0, 0));
    p.set_basal(100, at(0, 0));
    CHECK(p.bolus(300, at(0, 0)) == PumpErr::Ok);
    CHECK(p.trip(at(60000, 30)));                // 1 min in: 1.5 U bolus moved, then stopped
    const PumpStatus s = p.status();
    CHECK(!s.running);
    CHECK(s.deadman_tripped);
    CHECK_EQ(s.bolus_remaining_cu, 0);
    CHECK(!p.trip(at(60000, 40)));               // already stopped
    CHECK(p.bolus(100, at(60000, 50)) == PumpErr::Invalid);
    p.keepalive(at(3600000, 60));
    CHECK_EQ(p.status().delivered_total_mu, s.delivered_total_mu);  // nothing moves while tripped
    CHECK(p.set_basal(100, at(3600000, 70)) == PumpErr::Ok);         // only a new command restarts it
    CHECK(!p.status().deadman_tripped);
}
