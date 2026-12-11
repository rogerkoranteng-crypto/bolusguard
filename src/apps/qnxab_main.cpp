// bg-qnxab: the measuring side of the QNX ablations (test-only, QNX only, never in the image).
// tools/qnx_ablations_qnx.sh runs it from a root shell as `on -T bg_harness_t`, the one test type
// allowed to signal across the service uids and to read /dev/pump0 status.
//
//   bg-qnxab pump-kill --pid P [--ms 10000]     SIGKILL P (bolusguard), then watch /dev/pump0 every 2 ms:
//                                               when the writer left and came back, when the motor stopped,
//                                               insulin delivered after the kill.
//   bg-qnxab pump-watch [--ms 10000]            the same watch without a kill.
//   bg-qnxab ctl-kill --pid P [--ms 5000]       SIGKILL P (the controller), then ask bolusguard every 1 ms
//                                               until it raises "controller lost".
//   bg-qnxab pump-write [--bolus 500]           open /dev/pump0 for writing and ask for a bolus (centi-units),
//                                               as whoever runs it; prints what the driver said.
//
// Times are ClockCycles() deltas from the kill, printed in ms.
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <string>

#include "audit.h"
#include "common.h"
#include "ipc.h"
#include "pump_port.h"
#include "rt.h"
#include "wire.h"

using namespace bg;
using namespace bg::plat;
using bg::app::sleep_ms;

namespace {

double ms_since(uint64_t c0) { return static_cast<double>(cycles_to_ns(now_cycles() - c0)) / 1e6; }

int pump_kill(const app::Args& a) {
    const pid_t pid = static_cast<pid_t>(a.num("pid", 0));
    const double window = static_cast<double>(a.num("ms", 10000));
    int err = 0;
    auto pump = PumpPort::open("/dev/pump0", false, &err);
    if (!pump) { std::printf("pump-kill: cannot read /dev/pump0: %s\n", std::strerror(err)); return 2; }
    PumpWireStatus s{};
    if (pump->status(s) != 0) { std::printf("pump-kill: status failed\n"); return 2; }
    const int64_t mu0 = s.delivered_total_mu;
    std::printf("before: motor %s, basal %.2f U/h, writer %s, dead-man %s, supervisor losses %d\n",
                s.running ? "running" : "stopped", s.basal_cuh / 100.0, s.writer_attached ? "attached" : "none",
                s.deadman_tripped ? "TRIPPED" : "ok", s.supervisor_losses);
    const uint64_t c0 = now_cycles();
    if (pid > 0) {
        if (kill(pid, SIGKILL) != 0) { std::printf("pump-kill: kill %d: %s\n", pid, std::strerror(errno)); return 2; }
        std::printf("t=0.0 ms   SIGKILL pid %d\n", pid);
    } else {
        std::printf("t=0.0 ms   watching (no kill)\n");
    }
    PumpWireStatus prev = s;
    double stopped_at = -1, back_at = -1, left_at = -1;
    while (ms_since(c0) < window) {
        sleep_ms(2);
        PumpWireStatus n{};
        if (pump->status(n) != 0) {
            pump = PumpPort::open("/dev/pump0", false, &err);  // pumpd restarted underneath us
            if (!pump) { sleep_ms(5); pump = PumpPort::open("/dev/pump0", false, &err); }
            if (!pump) { std::printf("pump-kill: /dev/pump0 gone\n"); return 2; }
            continue;
        }
        const double t = ms_since(c0);
        if (n.writer_attached != prev.writer_attached) {
            std::printf("t=%.1f ms   writer %s\n", t, n.writer_attached ? "attached again (supervisor back)" : "gone");
            if (!n.writer_attached && left_at < 0) left_at = t;
            if (n.writer_attached && back_at < 0) back_at = t;
        }
        if (n.running != prev.running) {
            std::printf("t=%.1f ms   motor %s%s\n", t, n.running ? "running" : "STOPPED",
                        n.deadman_tripped ? " (dead-man)" : "");
            if (!n.running && stopped_at < 0) stopped_at = t;
        }
        prev = n;
    }
    std::printf("after %.0f ms: motor %s, basal %.2f U/h, writer %s, dead-man %s, supervisor losses %d\n", window,
                prev.running ? "running" : "stopped", prev.basal_cuh / 100.0, prev.writer_attached ? "attached" : "none",
                prev.deadman_tripped ? "TRIPPED" : "ok", prev.supervisor_losses);
    std::printf("RESULT writer_gone_ms=%.1f supervisor_back_ms=%.1f motor_stopped_ms=%.1f delivered_after_kill_mU=%lld "
                "motor_running_at_end=%d\n",
                left_at, back_at, stopped_at, static_cast<long long>(prev.delivered_total_mu - mu0), prev.running ? 1 : 0);
    return 0;
}

bool query(Client& c, StatusSnapshot& out) {
    static uint32_t seq = 1;
    QueryMsg q{};
    q.since_event = 0xffffffffu;  // no events, just the status
    q.max_events = 0;
    seal(q.h, MT_QUERY, seq++, sizeof q);
    QueryReplyHeader h{};
    if (c.send(&q, sizeof q, &h, sizeof h) < 0) return false;
    out = h.status;
    return true;
}

int ctl_kill(const app::Args& a) {
    const pid_t pid = static_cast<pid_t>(a.num("pid", 0));
    const double window = static_cast<double>(a.num("ms", 5000));
    auto c = Client::open("bolusguard");
    if (!c) { std::printf("ctl-kill: bolusguard not reachable\n"); return 2; }
    StatusSnapshot s{};
    if (!query(*c, s)) { std::printf("ctl-kill: query refused\n"); return 2; }
    std::printf("before: controller session %08x, alarms %#x\n", s.controller_session, s.alarms);
    if (s.alarms & AL_CONTROLLER_LOST) { std::printf("ctl-kill: controller already marked lost\n"); return 2; }
    const uint64_t c0 = now_cycles();
    if (kill(pid, SIGKILL) != 0) { std::printf("ctl-kill: kill %d: %s\n", pid, std::strerror(errno)); return 2; }
    std::printf("t=0.0 ms   SIGKILL controller pid %d\n", pid);
    double seen = -1;
    int polls = 0;
    while (ms_since(c0) < window) {
        if (query(*c, s)) {
            ++polls;
            if (s.alarms & AL_CONTROLLER_LOST) { seen = ms_since(c0); break; }
        }
        sleep_ms(1);
    }
    if (seen >= 0) std::printf("t=%.1f ms   bolusguard raised CONTROLLER_LOST (alarms %#x)\n", seen, s.alarms);
    else std::printf("no CONTROLLER_LOST within %.0f ms\n", window);
    std::printf("RESULT controller_lost_ms=%.1f polls=%d\n", seen, polls);
    return 0;
}

int pump_write(const app::Args& a) {
    const int32_t cu = static_cast<int32_t>(a.num("bolus", 500));
    int err = 0;
    auto p = PumpPort::open("/dev/pump0", true, &err);
    if (!p) {
        std::printf("pump-write: open /dev/pump0 for writing refused: %s (errno %d)\nRESULT opened=0 delivered_mU=0\n",
                    std::strerror(err), err);
        return 0;
    }
    PumpWireStatus s0{};
    p->status(s0);
    const int rb = p->set_basal(0);  // enables the motor at a zero rate, as a supervisor's first write does
    const int r = rb ? rb : p->bolus(cu);
    std::printf("pump-write: open allowed; bolus %.2f U returned %d (%s)\n", cu / 100.0, r, r ? std::strerror(-r) : "accepted");
    // Keep the dead-man fed while the motor runs, as a supervisor would.
    PumpWireStatus s{};
    for (int i = 0; i < 100; ++i) {  // 10 s
        p->keepalive();
        sleep_ms(100);
        if (p->status(s) == 0 && s.bolus_remaining_cu == 0 && i > 2) break;
    }
    std::printf("pump-write: delivered %.3f U in the next 10 s, bolus left %.2f U\nRESULT opened=1 delivered_mU=%lld\n",
                (s.delivered_total_mu - s0.delivered_total_mu) / 1000.0, s.bolus_remaining_cu / 100.0,
                static_cast<long long>(s.delivered_total_mu - s0.delivered_total_mu));
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    const app::Args args = app::parse_args(argc, argv);
    std::string cmd;
    for (auto& kv : args.kv)
        if (kv.first[0] == '_') { cmd = kv.second; break; }
    if (cmd == "pump-kill") return pump_kill(args);
    if (cmd == "pump-watch") {
        app::Args w = args;
        w.kv["pid"] = "0";
        return pump_kill(w);
    }
    if (cmd == "ctl-kill") return ctl_kill(args);
    if (cmd == "pump-write") return pump_write(args);
    std::fprintf(stderr, "usage: bg-qnxab pump-kill|ctl-kill --pid P [--ms N] | pump-write [--bolus CU]\n");
    return 2;
}
