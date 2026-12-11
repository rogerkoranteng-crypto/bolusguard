// cgmfeed: plays the recorded sensor readings to bolusguard in therapy time, one MsgSend per
// reading. On a real device this is the CGM radio driver.
//
//   cgmfeed --recording R.csv [--scenario S.scn] --t0 MS --speed N --start-min M [--run DIR]
#include <cstdio>
#include <cstring>

#include "common.h"
#include "ipc.h"
#include "replay.h"
#include "rt.h"
#include "scenario.h"
#include "wire.h"

using namespace bg;
using namespace bg::plat;

int main(int argc, char** argv) {
    const app::Args args = app::parse_args(argc, argv);
    if (args.has("run")) set_run_dir(args.str("run").c_str());
    const app::TimeBase tb = app::time_base(args);
    log_open("cgmfeed");
    Recording rec;
    std::string err;
    if (!load_recording(args.str("recording"), rec, err)) { std::fprintf(stderr, "cgmfeed: %s\n", err.c_str()); return 2; }
    Scenario sc;
    const bool have_sc = args.has("scenario") && load_scenario(args.str("scenario"), sc, err);
    set_fifo_priority(static_cast<int>(args.num("prio", 40)));
    if (!app::drop_to_user(args)) { std::fprintf(stderr, "cgmfeed: cannot switch to --user\n"); return 6; }

    std::unique_ptr<Client> link;
    int sent_row = -1;
    uint32_t seq = 0;
    bool on = true;
    size_t next_action = 0;
    for (;;) {
        const Clock c = tb.now();
        if (have_sc) {
            const int32_t wm = tb.window_minute(c.therapy_ms);
            while (next_action < sc.actions.size() && sc.actions[next_action].minute <= wm) {
                const Action& a = sc.actions[next_action++];
                if (a.kind == ActKind::SensorStop) { on = false; log_line(LogLevel::Warning, "sensor stopped (fault)"); }
                if (a.kind == ActKind::SensorStart) { on = true; log_line(LogLevel::Info, "sensor back"); }
            }
        }
        if (!link) {
            link = Client::open("bolusguard");
            if (!link) { app::sleep_ms(20); continue; }
            if (sent_row >= 0) --sent_row;  // resend the latest reading to a restarted supervisor
        }
        const int idx = rec.index_at(static_cast<int32_t>(c.therapy_ms / 60000));
        if (on && idx >= 0 && idx != sent_row) {
            const int from = sent_row < 0 ? idx : sent_row + 1;
            for (int i = from; i <= idx; ++i) {
                CgmMsg m;
                std::memset(&m, 0, sizeof m);
                m.sample_ms = static_cast<int64_t>(rec.rows[i].minute) * 60000;
                m.mgdl = rec.rows[i].cgm_mgdl;
                seal(m.h, MT_CGM, ++seq, sizeof m);
                SimpleReply r{};
                if (link->send(&m, sizeof m, &r, sizeof r) < 0) { link.reset(); break; }
                sent_row = i;
            }
        } else if (!on && idx >= 0) {
            sent_row = idx;  // readings during the outage are lost, as with a real sensor
        }
        app::sleep_ms(10);
    }
}
