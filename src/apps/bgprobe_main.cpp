// bgprobe: ask bolusguard for its state from a shell.
//   bgprobe status | events [N] | stats | ack
#include <cstdio>
#include <cstring>
#include <string>

#include "audit.h"
#include "common.h"
#include "ipc.h"
#include "rules.h"
#include "wire.h"

using namespace bg;
using namespace bg::plat;

int main(int argc, char** argv) {
    const app::Args args = app::parse_args(argc, argv);
    if (args.has("run")) set_run_dir(args.str("run").c_str());
    std::string cmd = "status";
    for (auto& kv : args.kv)
        if (kv.first[0] == '_') { cmd = kv.second; break; }
    auto c = Client::open("bolusguard");
    if (!c) { std::fprintf(stderr, "bgprobe: bolusguard not running\n"); return 1; }
    static uint32_t seq = 1;
    if (cmd == "stats") {
        QueryMsg q{};
        seal(q.h, MT_STATS, seq++, sizeof q);
        LatencyStats s{};
        if (c->send(&q, sizeof q, &s, sizeof s) < 0) return 1;
        std::printf("commands %llu  max %.1f us  mean %.1f us\n", static_cast<unsigned long long>(s.count), s.max_ns / 1000.0,
                    s.count ? s.sum_ns / 1000.0 / s.count : 0.0);
        for (int i = 0; i < 24; ++i)
            if (s.bucket[i]) std::printf("  %7llu us .. : %llu\n", 1ull << i, static_cast<unsigned long long>(s.bucket[i]));
        return 0;
    }
    if (cmd == "ack") {
        AckMsg a{};
        a.operator_id = 1;
        seal(a.h, MT_ACK, seq++, sizeof a);
        SimpleReply r{};
        const int n = c->send(&a, sizeof a, &r, sizeof r);
        std::printf(n < 0 ? "ack refused\n" : "acknowledged\n");
        return n < 0;
    }
    QueryMsg q{};
    q.since_event = 0;
    q.max_events = 64;
    seal(q.h, MT_QUERY, seq++, sizeof q);
    static unsigned char buf[sizeof(QueryReplyHeader) + 64 * sizeof(AuditEvent)];
    const int n = c->send(&q, sizeof q, buf, sizeof buf);
    if (n < static_cast<int>(sizeof(QueryReplyHeader))) return 1;
    QueryReplyHeader h;
    std::memcpy(&h, buf, sizeof h);
    const StatusSnapshot& s = h.status;
    std::printf("mode %s  cgm %d mg/dL  predicted %d  iob %.2f U  basal %.2f U/h (prescribed %.2f)  alarms %#x\n",
                mode_name(static_cast<Mode>(s.mode)), s.cgm_mgdl, s.predicted_mgdl, s.iob_cu / 100.0,
                s.effective_basal_cuh / 100.0, s.prescribed_basal_cuh / 100.0, s.alarms);
    if (cmd == "events") {
        const AuditEvent* ev = reinterpret_cast<const AuditEvent*>(buf + sizeof h);
        for (uint32_t i = 0; i < h.count; ++i)
            std::printf("#%u %8.1f min %-8s %-18s %s\n", ev[i].id, ev[i].therapy_ms / 60000.0,
                        event_kind_name(static_cast<EventKind>(ev[i].kind)), rule_name(static_cast<Rule>(ev[i].rule)), ev[i].text);
    }
    return 0;
}
