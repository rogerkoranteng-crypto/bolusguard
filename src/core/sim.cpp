#include "sim.h"

#include <cstring>
#include <fstream>
#include <memory>
#include <sstream>

namespace bg {

namespace {
std::string key_of(const std::string& line) {
    std::string k = line.substr(0, line.find('='));
    const size_t hash = k.find('#');
    if (hash != std::string::npos) k = k.substr(0, hash);
    while (!k.empty() && (k.back() == ' ' || k.back() == '\t')) k.pop_back();
    while (!k.empty() && (k.front() == ' ' || k.front() == '\t')) k.erase(0, 1);
    return k;
}
}  // namespace

std::string merge_policy_text(const std::string& text, const std::string& overrides) {
    if (overrides.empty()) return text;
    std::vector<std::string> keys;
    std::istringstream ov(overrides);
    std::string line;
    while (std::getline(ov, line))
        if (line.find('=') != std::string::npos) keys.push_back(key_of(line));
    std::string kept;
    std::istringstream in(text);
    while (std::getline(in, line)) {
        bool overridden = false;
        if (line.find('=') != std::string::npos)
            for (const std::string& k : keys) overridden |= (k == key_of(line));
        if (!overridden) kept += line + "\n";
    }
    return kept + overrides;
}

bool policy_for(const std::string& profile_path, const Scenario& sc, Policy& out, std::string& err) {
    std::string text;
    if (!profile_path.empty()) {
        std::ifstream f(profile_path);
        if (!f) { err = "cannot open " + profile_path; return false; }
        std::stringstream ss;
        ss << f.rdbuf();
        text = ss.str();
    }
    PolicyLoad r = load_policy_text(merge_policy_text(text, sc.policy_overrides), out);
    if (!r.ok) { err = r.error; return false; }
    return true;
}

namespace {

// Apply the supervisor's pump actions and report each result back, as bolusguard_main does.
// With pump_alive false every request fails as it would with the driver gone.
void apply_actions(Supervisor& g, PumpModel& pump, Clock c, bool pump_alive = true) {
    PumpAction acts[16];
    int n;
    while ((n = g.take_actions(acts, 16)) > 0) {
        for (int i = 0; i < n; ++i) {
            PumpErr e = PumpErr::Ok;
            if (!pump_alive) e = PumpErr::Invalid;
            else switch (acts[i].op) {
                case PumpOp::SetBasal: e = pump.set_basal(acts[i].value, c); break;
                case PumpOp::Bolus: e = pump.bolus(acts[i].value, c); break;
                case PumpOp::Stop: e = pump.stop(c); break;
            }
            g.on_pump_result(acts[i].op, acts[i].value, static_cast<int>(e), c, nullptr);
        }
    }
}

}  // namespace

SimResult run_sim(const Scenario& sc, const Recording& rec, const Policy& policy, const SimOptions& opt) {
    SimResult res;
    const int64_t therapy0 = static_cast<int64_t>(sc.start_min) * 60000;
    const int64_t wall0 = 1000000;
    const int64_t end_ms = therapy0 + static_cast<int64_t>(sc.length_min) * 60000;
    res.record.window_start_ms = therapy0;

    auto clock_at = [&](int64_t wall) { return Clock{therapy0 + (wall - wall0) * opt.speed, wall}; };

    PumpModel pump(opt.pump);
    pump.reset(clock_at(wall0));

    auto guard = std::make_unique<Supervisor>(policy);
    {
        const PumpStatus ps = pump.status();
        guard->start(clock_at(wall0), ps, nullptr, 0, false);
        apply_actions(*guard, pump, clock_at(wall0));
    }
    uint32_t seen_event = 0;
    auto drain = [&]() {
        if (!guard) return;
        AuditEvent buf[64];
        for (;;) {
            const int n = guard->events_since(seen_event, buf, 64);
            if (n == 0) break;
            for (int i = 0; i < n; ++i) res.record.events.push_back(buf[i]);
            seen_event = buf[n - 1].id;
        }
    };

    uint32_t next_session = 0x5e550001;
    uint32_t pid = 4001;
    std::unique_ptr<Controller> ctl(new Controller(sc, rec, opt.controller, next_session++, pid++));
    ctl->begin(therapy0, wall0);
    bool ctl_alive = true;
    int64_t ctl_restart_at = -1;
    int crash_loop_left = 0;
    int64_t crash_after_start_at = -1;

    bool guard_alive = true;
    int64_t guard_restart_at = -1;
    bool sensor_on = true;
    bool pump_alive = true;
    int64_t pump_restart_at = -1;
    int last_cgm_row = -1;
    int64_t last_keepalive = wall0;
    size_t next_proc = 0;
    int32_t last_trace_min = -1;

    std::vector<OutMsg> out;
    std::vector<Action> proc_unused;

    for (int64_t wall = wall0;; wall += opt.step_wall_ms) {
        const Clock c = clock_at(wall);
        if (c.therapy_ms > end_ms) break;
        const int32_t wmin = static_cast<int32_t>((c.therapy_ms - therapy0) / 60000);

        pump.advance(c);

        // Process-level actions from the scenario.
        while (next_proc < sc.actions.size() && sc.actions[next_proc].minute <= wmin) {
            const Action& a = sc.actions[next_proc++];
            switch (a.kind) {
                case ActKind::Crash:
                    if (ctl_alive) {
                        ctl_alive = false;
                        ctl_restart_at = wall + opt.ctl_restart_ms;
                        if (guard_alive) guard->on_controller_died(c);  // kernel disconnect pulse
                    }
                    break;
                case ActKind::CrashLoop:
                    crash_loop_left = a.value;
                    if (ctl_alive) {
                        ctl_alive = false;
                        ctl_restart_at = wall + opt.ctl_restart_ms;
                        if (guard_alive) guard->on_controller_died(c);
                    }
                    break;
                case ActKind::PumpOverdeliver: pump.set_overdelivery_pct(a.value); break;
                case ActKind::PumpReservoir: pump.set_reservoir_mu(static_cast<int64_t>(a.value) * 10); break;
                case ActKind::KillPump:
                    pump_alive = false;  // /dev/pump0 gone; the kernel tells bolusguard at once
                    pump_restart_at = a.value > 0 ? wall + a.value : -1;
                    if (guard_alive) guard->on_pump_lost(c);
                    break;
                case ActKind::SensorStop: sensor_on = false; break;
                case ActKind::SensorStart: sensor_on = true; break;
                case ActKind::KillGuard:
                    if (guard_alive) {
                        drain();
                        guard_alive = false;
                        guard.reset();
                        guard_restart_at = wall + a.value;
                    }
                    break;
                case ActKind::Ack:
                    if (guard_alive) guard->on_ack(c);
                    break;
                case ActKind::DirectPumpWrite:
                    // Only meaningful with real processes and a real security policy (bg-e2e).
                    break;
                default: break;  // controller-level, handled inside Controller
            }
        }

        // slm brings the pump driver back: a fresh process, counters from zero.
        if (!pump_alive && pump_restart_at >= 0 && wall >= pump_restart_at) {
            pump.reset(c);
            pump_alive = true;
            pump_restart_at = -1;
        }
        // slm brings the controller back.
        if (!ctl_alive && ctl_restart_at >= 0 && wall >= ctl_restart_at) {
            ctl.reset(new Controller(sc, rec, opt.controller, next_session++, pid++));
            ctl->begin(c.therapy_ms, wall);
            ctl_alive = true;
            ctl_restart_at = -1;
            if (crash_loop_left > 0) {
                --crash_loop_left;
                crash_after_start_at = wall + 3 * opt.step_wall_ms;
            }
        }
        // The supervisor is restarted (slm) and rebuilds from the pump.
        if (!guard_alive && guard_restart_at >= 0 && wall >= guard_restart_at) {
            guard.reset(new Supervisor(policy));
            BolusRecord hist[64];
            const int nh = pump.history(hist, 64);
            guard->start(c, pump.status(), hist, nh, true);
            seen_event = 0;
            apply_actions(*guard, pump, c, pump_alive);
            guard_alive = true;
            guard_restart_at = -1;
            last_cgm_row = -1;  // the sensor feed resends its latest sample on reconnect
            if (ctl_alive) {  // reconnect: name_open + HELLO again, with a new session
                ctl->set_session(next_session++);
                ctl->begin(c.therapy_ms, wall);
            }
        }

        // Sensor feed.
        if (guard_alive && sensor_on) {
            const int idx = rec.index_at(static_cast<int32_t>(c.therapy_ms / 60000));
            if (idx >= 0 && idx != last_cgm_row) {
                const int from = last_cgm_row < 0 ? idx : last_cgm_row + 1;
                for (int i = from; i <= idx; ++i) {
                    CgmMsg m;
                    std::memset(&m, 0, sizeof m);
                    m.sample_ms = static_cast<int64_t>(rec.rows[i].minute) * 60000;
                    m.mgdl = rec.rows[i].cgm_mgdl;
                    seal(m.h, MT_CGM, static_cast<uint32_t>(i + 1), sizeof m);
                    guard->on_cgm(&m, sizeof m, c);
                }
                last_cgm_row = idx;
            }
        }

        // Controller.
        if (ctl_alive) {
            if (crash_after_start_at >= 0 && wall >= crash_after_start_at) {
                crash_after_start_at = -1;
                ctl_alive = false;
                ctl_restart_at = wall + opt.ctl_restart_ms;
                if (guard_alive) guard->on_controller_died(c);
            }
        }
        if (ctl_alive) {
            out.clear();
            proc_unused.clear();
            ctl->step(c.therapy_ms, wall, out, proc_unused);
            for (const OutMsg& m : out) {
                if (!guard_alive) break;  // MsgSend fails; controller will reconnect later
                switch (m.type) {
                    case MT_HELLO: guard->on_hello(m.bytes.data(), m.len, c); break;
                    case MT_HEARTBEAT: guard->on_heartbeat(m.bytes.data(), m.len, c); break;
                    case MT_COMMAND: {
                        ++res.commands_sent;
                        const Outcome o = guard->on_command(m.bytes.data(), m.len, c);
                        VerdictReply r;
                        std::memset(&r, 0, sizeof r);
                        CommandMsg cm;
                        std::memcpy(&cm, m.bytes.data(), sizeof cm);
                        r.seq = cm.h.seq;
                        r.verdict = static_cast<uint16_t>(o.verdict);
                        r.rule = static_cast<uint16_t>(o.rule);
                        r.allowed_cu = o.allowed_cu;
                        ctl->on_verdict(r, c.therapy_ms);
                        break;
                    }
                    default: break;
                }
                apply_actions(*guard, pump, c, pump_alive);
            }
        }

        if (guard_alive) {
            guard->on_tick(c);
            apply_actions(*guard, pump, c, pump_alive);
            if (wall - last_keepalive >= policy.pump_keepalive_ms) {
                PumpStatus ps;  // valid=false when the driver is gone
                if (pump_alive) {
                    pump.keepalive(c);
                    ps = pump.status();
                }
                guard->on_pump_status(ps, c);
                apply_actions(*guard, pump, c, pump_alive);
                last_keepalive = wall;
            }
            drain();
        }

        if (wmin != last_trace_min) {
            last_trace_min = wmin;
            const PumpStatus ps = pump.status();
            res.record.pump.push_back(PumpSample{wmin, ps.basal_cuh, ps.running});
            const Mode md = guard_alive ? guard->mode() : Mode::Starting;
            const uint8_t trace_mode = guard_alive ? static_cast<uint8_t>(md) : kModeSupervisorDown;
            if (res.record.modes_seen.empty() || res.record.modes_seen.back() != md) res.record.modes_seen.push_back(md);
            int32_t g = rec.cgm_at(static_cast<int32_t>(c.therapy_ms / 60000));
            res.trace.push_back(TracePoint{wmin, g, guard_alive ? guard->iob_cu(c.therapy_ms) : -1, ps.basal_cuh,
                                           ps.delivered_total_mu, trace_mode});
            StatusSnapshot snap{};
            if (guard_alive) snap = guard->snapshot(c);
            else snap.mode = kModeSupervisorDown;
            snap.effective_basal_cuh = ps.basal_cuh;
            res.snapshots.push_back(snap);
        }
    }

    drain();
    res.record.final_mode = guard ? guard->mode() : Mode::Starting;
    BolusRecord hist[64];
    const int nh = pump.history(hist, 64);
    for (int i = 0; i < nh; ++i) res.record.bolus_sizes_cu.push_back(hist[i].cu);
    const int64_t over = pump.status().delivered_total_mu - pump.requested_mu();
    res.record.final_overdelivery_cu = over > 0 ? over / 10 : 0;
    res.judgement = judge(sc, res.record, 3);
    return res;
}

}  // namespace bg
