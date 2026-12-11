// Test rig: one supervisor with a well-behaved controller and sensor.
#pragma once
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "supervisor.h"
#include "expect.h"

using namespace bg;

namespace {

constexpr int64_t kMin = 60000;

// One supervisor plus a well-behaved controller and sensor, advanced minute by minute.
// Wall time runs at 100 ms per therapy minute (speed 600), heartbeats every minute.
struct Rig {
    Policy p;
    Supervisor g;
    int64_t t = 10 * 60 * kMin;  // therapy clock
    int64_t w = 50000;           // wall clock
    uint32_t seq = 0;
    uint32_t session = 0xabc001;
    std::vector<PumpAction> acts;

    explicit Rig(const Policy& pol = Policy(), bool connect = true) : p(pol), g(pol) {
        PumpStatus ps;
        ps.valid = true;
        g.start(clk(), ps, nullptr, 0, false);
        drain();
        if (connect) hello();
    }
    Clock clk() const { return Clock{t, w}; }
    void drain() {
        PumpAction a[16];
        int n;
        while ((n = g.take_actions(a, 16)) > 0) acts.insert(acts.end(), a, a + n);
    }
    void hello() {
        HelloMsg h;
        std::memset(&h, 0, sizeof h);
        h.session = session;
        h.pid = 77;
        seal(h.h, MT_HELLO, ++seq, sizeof h);
        g.on_hello(&h, sizeof h, clk());
        drain();
    }
    void heartbeat() {
        HeartbeatMsg h;
        std::memset(&h, 0, sizeof h);
        h.session = session;
        h.sent_wall_ms = w;
        seal(h.h, MT_HEARTBEAT, ++seq, sizeof h);
        g.on_heartbeat(&h, sizeof h, clk());
    }
    void cgm(int32_t mgdl) {
        CgmMsg m;
        std::memset(&m, 0, sizeof m);
        m.sample_ms = t;
        m.mgdl = mgdl;
        seal(m.h, MT_CGM, ++seq, sizeof m);
        g.on_cgm(&m, sizeof m, clk());
        drain();
    }
    // Pass minutes with heartbeats (unless silent) and ticks.
    void pass(int minutes, bool heartbeats = true) {
        for (int i = 0; i < minutes; ++i) {
            t += kMin;
            w += 100;
            if (heartbeats) heartbeat();
            g.on_tick(clk());
            drain();
        }
    }
    void glucose_series(std::initializer_list<int32_t> values, int every_min = 15) {
        for (int32_t v : values) {
            cgm(v);
            pass(every_min);
        }
    }
    CommandMsg cmd(CmdKind k, int32_t amount, BolusSource src = BolusSource::None) {
        CommandMsg m;
        std::memset(&m, 0, sizeof m);
        m.issued_wall_ms = w;
        m.bg_time_ms = -1;
        m.session = session;
        m.kind = static_cast<uint8_t>(k);
        m.source = static_cast<uint8_t>(k == CmdKind::Bolus && src == BolusSource::None ? BolusSource::Manual : src);
        m.amount_cu = amount;
        m.carbs_g = k == CmdKind::Bolus ? kCarbsUncountedMeal : -1;
        m.bg_mgdl = -1;
        m.declared_iob_cu = -1;
        return m;
    }
    Outcome send(CommandMsg m) {
        seal(m.h, MT_COMMAND, ++seq, sizeof m);
        Outcome o = g.on_command(&m, sizeof m, clk());
        drain();
        if (std::getenv("BG_TEST_VERBOSE")) std::printf("      -> %s %s\n", rule_name(o.rule), o.text);
        return o;
    }
    // carbs: grams, 0 (correction), kCarbsUndeclared or kCarbsUncountedMeal - always explicit.
    Outcome bolus(int32_t cu, int32_t carbs) {
        CommandMsg m = cmd(CmdKind::Bolus, cu);
        m.carbs_g = carbs;
        return send(m);
    }
    Outcome basal(int32_t cuh) { return send(cmd(CmdKind::SetBasal, cuh)); }
    bool last_basal_is(int32_t v) const {
        for (auto it = acts.rbegin(); it != acts.rend(); ++it)
            if (it->op == PumpOp::SetBasal) return it->value == v;
        return false;
    }
    bool saw(PumpOp op) const {
        for (const PumpAction& a : acts)
            if (a.op == op) return true;
        return false;
    }
    void pump(const PumpStatus& s) {
        g.on_pump_status(s, clk());
        drain();
    }
    bool has_event(EventKind k, Rule r) const {
        AuditEvent ev[512];
        const int n = g.events_since(0, ev, 512);
        for (int i = 0; i < n; ++i)
            if (ev[i].kind == static_cast<uint16_t>(k) && ev[i].rule == static_cast<uint16_t>(r)) return true;
        return false;
    }
};

}  // namespace
