// pumpd (host build): the simulated pump motor behind a socket, so the processes can be run
// and tested on Linux. The QNX build is a real resource manager at /dev/pump0
// (src/platform/qnx/pumpd_resmgr.cpp) with the same rules:
//   - only bolusguard may open the pump for commands, and only one writer at a time;
//   - anyone permitted may read status;
//   - the motor stops itself if the writer goes quiet (dead-man), whatever the writer is doing.
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <map>

#include "../../apps/common.h"
#include "ipc.h"
#include "pump_model.h"
#include "pump_port.h"
#include "pump_proto_host.h"
#include "rt.h"
#include "scenario.h"

using namespace bg;
using namespace bg::plat;

int main(int argc, char** argv) {
    const app::Args args = app::parse_args(argc, argv);
    if (args.has("run")) set_run_dir(args.str("run").c_str());
    const app::TimeBase tb = app::time_base(args);
    PumpConfig cfg;
    cfg.deadman_ms = static_cast<int32_t>(args.num("deadman-ms", 1000));
    PumpModel pump(cfg);
    pump.reset(tb.now());

    Scenario sc;
    bool have_sc = false;
    if (args.has("scenario")) {
        std::string err;
        have_sc = load_scenario(args.str("scenario"), sc, err);
        if (!have_sc) { std::fprintf(stderr, "pumpd: %s\n", err.c_str()); return 2; }
    }
    size_t next_action = 0;

    log_open("pumpd");
    auto srv = Server::attach("pump0", 50);
    if (!srv) { std::perror("pumpd: attach"); return 1; }
    srv->set_periodic(PC_SCENARIO, 5);
    log_line(LogLevel::Info, "pump0 ready (deadman %d ms)", cfg.deadman_ms);

    std::map<int, bool> writer_conn;  // conn -> opened for write
    int writer = -1;
    int supervisor_losses = 0;
    bool was_tripped = false;
    alignas(8) unsigned char buf[256];

    for (;;) {
        const Rx rx = srv->receive(buf, sizeof buf);
        const Clock c = tb.now();
        if (rx.kind == Rx::Error) continue;
        if (rx.kind == Rx::Pulse) {
            if (rx.pulse_code == PC_DISCONNECT) {
                writer_conn.erase(rx.conn);
                if (rx.conn == writer) {
                    writer = -1;
                    if (supervisor_losses < 255) ++supervisor_losses;
                    log_line(LogLevel::Warning, "writer closed the pump; dead-man timer still running");
                }
            }
            pump.advance(c);
            if (have_sc) {
                const int32_t wm = tb.window_minute(c.therapy_ms);
                while (next_action < sc.actions.size() && sc.actions[next_action].minute <= wm) {
                    const Action& a = sc.actions[next_action++];
                    if (a.kind == ActKind::PumpReservoir) pump.set_reservoir_mu(static_cast<int64_t>(a.value) * 10);
                    if (a.kind == ActKind::PumpOverdeliver) {
                        pump.set_overdelivery_pct(a.value);
                        log_line(LogLevel::Warning, "fault injected: motor delivers %d%% of its count", a.value);
                    }
                }
            }
            const bool tripped = pump.status().deadman_tripped;
            if (tripped && !was_tripped) log_line(LogLevel::Critical, "dead-man: no supervisor refresh for %d ms, motor stopped", cfg.deadman_ms);
            was_tripped = tripped;
            continue;
        }
        if (rx.len != sizeof(HostPumpReq)) { srv->reply_error(rx.rcvid, EINVAL); continue; }
        HostPumpReq req;
        std::memcpy(&req, buf, sizeof req);

        if (req.op == HOST_POP_OPEN_WRITE) {
            if (!srv->permitted(rx, Perm::PumpWrite)) {
                log_line(LogLevel::Warning, "refused write open from connection %d (not the supervisor)", rx.conn);
                srv->reply_error(rx.rcvid, EPERM);
            } else if (writer >= 0 && writer != rx.conn) {
                srv->reply_error(rx.rcvid, EBUSY);
            } else {
                writer = rx.conn;
                writer_conn[rx.conn] = true;
                srv->reply(rx.rcvid, nullptr, 0);
            }
            continue;
        }
        if (req.op == HOST_POP_OPEN_READ) {
            if (!srv->permitted(rx, Perm::PumpRead)) { srv->reply_error(rx.rcvid, EPERM); continue; }
            writer_conn[rx.conn] = false;
            srv->reply(rx.rcvid, nullptr, 0);
            continue;
        }
        const bool is_writer = writer_conn.count(rx.conn) && writer_conn[rx.conn];
        if (!writer_conn.count(rx.conn)) { srv->reply_error(rx.rcvid, EBADF); continue; }
        PumpErr e = PumpErr::Ok;
        switch (req.op) {
            case POP_STATUS: {
                pump.advance(c);
                const PumpStatus s = pump.status();
                PumpWireStatus w{};
                w.delivered_total_mu = s.delivered_total_mu;
                w.counted_mu = pump.counted_mu();
                w.requested_mu = pump.requested_mu();
                w.reservoir_mu = pump.reservoir_mu();
                w.therapy_ms = c.therapy_ms;
                w.basal_cuh = s.basal_cuh;
                w.bolus_remaining_cu = s.bolus_remaining_cu;
                w.running = s.running;
                w.deadman_tripped = s.deadman_tripped;
                w.writer_attached = writer >= 0;
                w.supervisor_losses = static_cast<uint8_t>(supervisor_losses);
                w.overdelivery_pct = 0;
                srv->reply(rx.rcvid, &w, sizeof w);
                continue;
            }
            case POP_HISTORY: {
                PumpHistory h{};
                h.count = pump.history(h.rec, 32);
                srv->reply(rx.rcvid, &h, sizeof h);
                continue;
            }
            default: break;
        }
        if (!is_writer) { srv->reply_error(rx.rcvid, EPERM); continue; }
        switch (req.op) {
            case POP_SET_BASAL: e = pump.set_basal(req.value, c); break;
            case POP_BOLUS: e = pump.bolus(req.value, c); break;
            case POP_STOP: e = pump.stop(c); break;
            case POP_KEEPALIVE: pump.keepalive(c); break;
            default: e = PumpErr::Invalid; break;
        }
        if (e == PumpErr::Ok) srv->reply(rx.rcvid, nullptr, 0);
        else srv->reply_error(rx.rcvid, static_cast<int>(e));
    }
}
