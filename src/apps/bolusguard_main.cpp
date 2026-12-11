// bolusguard: the independent safety supervisor process.
//
// One thread, one channel, no polling. It blocks in receive() and wakes for exactly four
// things: a message (command, heartbeat, glucose, console query), a deadline pulse from its
// one-shot timer, the periodic pump-refresh pulse, or a death notice for the controller (the
// kernel's disconnect pulse). Every pump write goes from here; the
// controller has no path to the motor.
//
//   bolusguard --policy FILE [--pump /dev/pump0] [--prio 50] [--t0 MS --speed N --start-min M]
//              [--user UID:GID] [--run DIR]
#include <cerrno>
#include <cstdio>
#include <cstring>

#include "common.h"
#include "ipc.h"
#include "pump_port.h"
#include "rt.h"
#include "supervisor.h"

using namespace bg;
using namespace bg::plat;

namespace {

struct Runtime {
    app::TimeBase tb;
    Policy pol;
    std::unique_ptr<Supervisor> sup;
    std::unique_ptr<PumpPort> pump;
    std::unique_ptr<Server> srv;
    int controller_conn = -1;
    uint32_t dead_session = 0;  // session we already reported dead (disconnect and replacement both fire)
    uint32_t logged_event = 0;
    LatencyStats lat{};
    int pump_failures = 0;
    std::string pump_path = "/dev/pump0";
};

// Apply pump actions in order and report each result to the supervisor. Returns true and fills
// *refusal if a bolus it had accepted was refused by the pump (the controller must hear that).
bool apply_actions(Runtime& rt, Outcome* refusal = nullptr) {
    bool refused = false;
    PumpAction a[16];
    int n;
    while ((n = rt.sup->take_actions(a, 16)) > 0) {
        for (int i = 0; i < n; ++i) {
            int r = -EIO;  // no pump connection: every request fails
            if (rt.pump) switch (a[i].op) {
                case PumpOp::SetBasal: r = rt.pump->set_basal(a[i].value); break;
                case PumpOp::Bolus: r = rt.pump->bolus(a[i].value); break;
                case PumpOp::Stop:
                    trace(TR_PUMP_STOP, 0, 0);
                    r = rt.pump->stop();
                    break;
            }
            if (r != 0) {
                log_line(LogLevel::Critical, "pump refused op %d value %d: %s", static_cast<int>(a[i].op), a[i].value,
                         std::strerror(-r));
                ++rt.pump_failures;
            }
            Outcome o;
            if (rt.sup->on_pump_result(a[i].op, a[i].value, -r, rt.tb.now(), &o)) {
                refused = true;
                if (refusal) *refusal = o;
            }
        }
    }
    return refused;
}

void flush_audit(Runtime& rt) {
    AuditEvent ev[32];
    int n;
    while ((n = rt.sup->events_since(rt.logged_event, ev, 32)) > 0) {
        for (int i = 0; i < n; ++i) {
            const AuditEvent& e = ev[i];
            const LogLevel lvl = e.severity >= static_cast<uint8_t>(Severity::Critical) ? LogLevel::Critical
                                 : e.severity >= static_cast<uint8_t>(Severity::Caution) ? LogLevel::Warning
                                                                                          : LogLevel::Info;
            log_line(lvl, "#%u t=%.1fmin %s %s cgm=%d: %s", e.id, e.therapy_ms / 60000.0,
                     event_kind_name(static_cast<EventKind>(e.kind)), rule_name(static_cast<Rule>(e.rule)), e.c, e.text);
            if (e.kind == static_cast<uint16_t>(EventKind::Delivery) &&
                (e.rule == static_cast<uint16_t>(Rule::LowGlucose) || e.rule == static_cast<uint16_t>(Rule::PredictedLow)))
                trace(TR_LOW_SUSPEND, e.c, 0);
        }
        rt.logged_event = ev[n - 1].id;
    }
}

void arm_next_deadline(Runtime& rt) {
    const Deadlines d = rt.sup->next_deadlines();
    int64_t wall = d.wall_ms;
    if (d.therapy_ms >= 0) {
        const int64_t w2 = rt.tb.wall_for_therapy(d.therapy_ms);
        if (wall < 0 || w2 < wall) wall = w2;
    }
    rt.srv->arm_deadline(wall);
}

void record_latency(Runtime& rt, uint64_t ns) {
    rt.lat.count++;
    rt.lat.sum_ns += ns;
    if (ns > rt.lat.max_ns) rt.lat.max_ns = ns;
    uint64_t us = ns / 1000;
    int b = 0;
    while (us > 1 && b < 23) { us >>= 1; ++b; }
    rt.lat.bucket[b]++;
}

// Refresh the pump and read its status. If the driver went away, drop the connection and try to
// open /dev/pump0 again on every refresh until slm has restarted it; the supervisor keeps
// delivery stopped until a status read succeeds and a clinician acknowledges.
void poll_pump(Runtime& rt) {
    if (!rt.pump) {
        int err = 0;
        rt.pump = PumpPort::open(rt.pump_path.c_str(), true, &err);
        if (rt.pump) log_line(LogLevel::Warning, "pump driver reachable again; reopened %s", rt.pump_path.c_str());
    }
    PumpWireStatus w{};
    int s = -EIO;
    if (rt.pump) {
        const int r = rt.pump->keepalive();
        s = r == 0 ? rt.pump->status(w) : r;
    }
    PumpStatus st;
    if (s == 0) {
        st = to_status(w);
        rt.pump_failures = 0;
    } else {
        st.valid = false;
        if (rt.pump_failures++ == 0) log_line(LogLevel::Critical, "pump status failed: %s", std::strerror(-s));
        rt.pump.reset();  // closes the dead connection; reopened on a later refresh
    }
    rt.sup->on_pump_status(st, rt.tb.now());
}

void controller_gone(Runtime& rt, const char* how) {
    const StatusSnapshot s = rt.sup->snapshot(rt.tb.now());
    if (s.controller_session == 0 || s.controller_session == rt.dead_session) return;
    rt.dead_session = s.controller_session;
    trace(TR_CONTROLLER_DIED, static_cast<int>(s.controller_session), 0);
    log_line(LogLevel::Warning, "controller session %08x gone (%s)", s.controller_session, how);
    rt.sup->on_controller_died(rt.tb.now());
    rt.controller_conn = -1;
}

}  // namespace

int main(int argc, char** argv) {
    const app::Args args = app::parse_args(argc, argv);
    if (args.has("run")) set_run_dir(args.str("run").c_str());
    Runtime rt;
    rt.tb = app::time_base(args);
    log_open("bolusguard");

    // A policy that does not load is a reason not to run at all.
    const PolicyLoad pl = load_policy_file(args.str("policy", "/etc/bolusguard/patient.prof"), rt.pol);
    if (!pl.ok) {
        log_line(LogLevel::Critical, "refusing to start: policy: %s", pl.error.c_str());
        std::fprintf(stderr, "bolusguard: policy: %s\n", pl.error.c_str());
        return 2;
    }
#ifdef BG_ABLATE_PROJECTION
    // Never shipped: the bolusguard-ablated test binary (CMakeLists.txt) keeps only the fixed limits, the
    // same switch-off as limits_only() in src/apps/fuzz_main.cpp, to show what the projection adds.
    rt.pol.projected_floor_mgdl = -1000000;
    rt.pol.calc_tol_cu = 1000000;
    log_line(LogLevel::Warning, "ABLATED BUILD: glucose projection and calculator check off");
#endif

    // Lock pages before the pump is opened: once basal is set, pumpd's dead-man clock is running and
    // faulting in the whole process here would eat into that second.
    if (!lock_memory()) log_line(LogLevel::Warning, "mlockall refused (%s); pages may be swapped out", std::strerror(errno));
    const int prio = static_cast<int>(args.num("prio", 50));
    if (!set_fifo_priority(prio)) log_line(LogLevel::Warning, "SCHED_FIFO %d not granted; running at default priority", prio);

    int perr = 0;
    rt.pump_path = args.str("pump", "/dev/pump0");
    rt.pump = PumpPort::open(rt.pump_path.c_str(), true, &perr);
    if (!rt.pump) {
        log_line(LogLevel::Critical, "cannot open pump for writing: %s", std::strerror(perr));
        return 3;
    }

    // Rebuild from the pump: it remembers what it delivered even if we did not survive.
    PumpWireStatus w{};
    PumpHistory hist{};
    PumpStatus ps;
    if (rt.pump->status(w) == 0) ps = to_status(w);
    rt.pump->history(hist);
    // supervisor_losses: the pump saw an earlier supervisor go, even if it never delivered (a
    // fast slm restart inside the dead-man window leaves no other trace).
    const bool restarted = w.supervisor_losses > 0 || w.delivered_total_mu > 0 || w.deadman_tripped || hist.count > 0;
    rt.sup.reset(new Supervisor(rt.pol));
    rt.sup->start(rt.tb.now(), ps, hist.rec, hist.count, restarted);
    apply_actions(rt);

    rt.srv = Server::attach("bolusguard", prio);
    if (!rt.srv) {
        log_line(LogLevel::Critical, "cannot attach name: %s", std::strerror(errno));
        return 4;
    }
    if (!app::drop_to_user(args)) { log_line(LogLevel::Critical, "cannot switch to --user %s", args.str("user").c_str()); return 6; }
    drop_privileges();
    rt.srv->set_periodic(PC_KEEPALIVE, rt.pol.pump_keepalive_ms);
    log_line(LogLevel::Info, "supervising (prio %d, speed %lld, %s)", prio, static_cast<long long>(rt.tb.speed),
             restarted ? "restarted" : "fresh start");
    flush_audit(rt);

    // A receive that keeps failing means the channel is broken. Retrying at FIFO 50 would starve
    // everything below us, so after a short run of failures we exit: pumpd's dead-man stops the
    // motor within a second and slm starts a fresh supervisor.
    constexpr int kMaxReceiveErrors = 8;
    int receive_errors = 0;
    alignas(8) unsigned char buf[256];
    for (;;) {
        arm_next_deadline(rt);
        const Rx rx = rt.srv->receive(buf, sizeof buf);
        const uint64_t c0 = now_cycles();
        if (rx.kind == Rx::Error) {
            log_line(LogLevel::Critical, "receive failed: %s", std::strerror(rx.err));
            if (++receive_errors >= kMaxReceiveErrors) {
                log_line(LogLevel::Critical, "%d receive failures in a row; exiting so the pump dead-man takes over",
                         receive_errors);
                return 7;
            }
            continue;
        }
        receive_errors = 0;

        if (rx.kind == Rx::Pulse) {
            switch (rx.pulse_code) {
                case PC_DEADLINE:
                    trace(TR_DEADLINE, 0, 0);
                    rt.sup->on_tick(rt.tb.now());
                    break;
                case PC_KEEPALIVE:
                    poll_pump(rt);
                    rt.sup->on_tick(rt.tb.now());
                    break;
                case PC_DISCONNECT:
#ifndef BG_ABLATE_DISCONNECT  // test-only bolusguard-nopulse: the kernel's death notice is ignored
                    if (rx.conn == rt.controller_conn) controller_gone(rt, "connection closed");
#endif
                    break;
                case PC_SERVER_GONE:  // a server we hold a connection to died
                    if (rt.pump && rx.pulse_value == rt.pump->connection_id()) {
                        log_line(LogLevel::Critical, "pump driver died (connection %d)", rx.pulse_value);
                        rt.pump.reset();  // close the dead fd; poll_pump() reopens after slm restarts pumpd
                        rt.sup->on_pump_lost(rt.tb.now());
                    } else {
                        log_line(LogLevel::Warning, "server on connection %d died (not the pump)", rx.pulse_value);
                    }
                    break;
                default: break;
            }
            apply_actions(rt);
            flush_audit(rt);
            continue;
        }

        MsgHeader h{};
        if (rx.len >= sizeof h) std::memcpy(&h, buf, sizeof h);
        const Clock now = rt.tb.now();
        switch (h.type) {
            case MT_COMMAND: {
                if (!rt.srv->permitted(rx, Perm::Command)) { rt.srv->reply_error(rx.rcvid, EPERM); break; }
                trace(TR_CMD_RECEIVED, static_cast<int>(h.seq), 0);
                Outcome o = rt.sup->on_command(buf, rx.len, now);
                apply_actions(rt, &o);  // the pump is told before the controller hears back
                VerdictReply r{};
                r.seq = h.seq;
                r.verdict = static_cast<uint16_t>(o.verdict);
                r.rule = static_cast<uint16_t>(o.rule);
                r.allowed_cu = o.allowed_cu;
                r.event_id = o.event_id;
                std::snprintf(r.text, sizeof r.text, "%s", o.text);
                trace(TR_VERDICT, static_cast<int>(h.seq), (static_cast<int>(o.verdict) << 16) | static_cast<int>(o.rule));
                record_latency(rt, cycles_to_ns(now_cycles() - c0));
                rt.srv->reply(rx.rcvid, &r, sizeof r);
                break;
            }
            case MT_HELLO: {
                if (!rt.srv->permitted(rx, Perm::Command)) { rt.srv->reply_error(rx.rcvid, EPERM); break; }
                // A new controller start: the previous one (if any) is gone.
                if (rt.controller_conn >= 0 && rt.controller_conn != rx.conn) controller_gone(rt, "replaced");
                rt.sup->on_hello(buf, rx.len, now);
                rt.controller_conn = rx.conn;
                rt.dead_session = 0;
                SimpleReply r{0, rt.sup->last_event_id()};
                rt.srv->reply(rx.rcvid, &r, sizeof r);
                break;
            }
            case MT_HEARTBEAT: {
                if (!rt.srv->permitted(rx, Perm::Command)) { rt.srv->reply_error(rx.rcvid, EPERM); break; }
                rt.sup->on_heartbeat(buf, rx.len, now);
                SimpleReply r{0, 0};
                rt.srv->reply(rx.rcvid, &r, sizeof r);
                break;
            }
            case MT_CGM: {
                if (!rt.srv->permitted(rx, Perm::Cgm)) { rt.srv->reply_error(rx.rcvid, EPERM); break; }
                rt.sup->on_cgm(buf, rx.len, now);
                SimpleReply r{0, 0};
                rt.srv->reply(rx.rcvid, &r, sizeof r);
                break;
            }
            case MT_QUERY: {
                if (!rt.srv->permitted(rx, Perm::Query) || validate(buf, rx.len, nullptr) != WireError::Ok) {
                    rt.srv->reply_error(rx.rcvid, EPERM);
                    break;
                }
                QueryMsg q;
                std::memcpy(&q, buf, sizeof q);
                static unsigned char out[sizeof(QueryReplyHeader) + 64 * sizeof(AuditEvent)];
                QueryReplyHeader qh{};
                qh.status = rt.sup->snapshot(now);
                const int cap = q.max_events < 64 ? static_cast<int>(q.max_events) : 64;
                AuditEvent* ev = reinterpret_cast<AuditEvent*>(out + sizeof qh);
                qh.count = static_cast<uint32_t>(rt.sup->events_since(q.since_event, ev, cap));
                std::memcpy(out, &qh, sizeof qh);
                rt.srv->reply(rx.rcvid, out, sizeof qh + qh.count * sizeof(AuditEvent));
                break;
            }
            case MT_STATS: {
                if (!rt.srv->permitted(rx, Perm::Query)) { rt.srv->reply_error(rx.rcvid, EPERM); break; }
                rt.srv->reply(rx.rcvid, &rt.lat, sizeof rt.lat);
                break;
            }
            case MT_ACK: {
                if (!rt.srv->permitted(rx, Perm::Ack) || validate(buf, rx.len, nullptr) != WireError::Ok) {
                    rt.srv->reply_error(rx.rcvid, EPERM);
                    break;
                }
                rt.sup->on_ack(now);
                SimpleReply r{0, rt.sup->last_event_id()};
                rt.srv->reply(rx.rcvid, &r, sizeof r);
                break;
            }
            default:
                // Unknown or damaged: if it came from the controller, the supervisor counts it.
                if (rt.srv->permitted(rx, Perm::Command)) {
                    const Outcome o = rt.sup->on_command(buf, rx.len, now);
                    VerdictReply r{};
                    r.seq = h.seq;
                    r.verdict = static_cast<uint16_t>(o.verdict);
                    r.rule = static_cast<uint16_t>(o.rule);
                    std::snprintf(r.text, sizeof r.text, "%s", o.text);
                    rt.srv->reply(rx.rcvid, &r, sizeof r);
                } else {
                    rt.srv->reply_error(rx.rcvid, ENOSYS);
                }
                break;
        }
        apply_actions(rt);
        flush_audit(rt);
    }
}
