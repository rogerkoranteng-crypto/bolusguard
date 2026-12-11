// The dose controller: the ordinary, complex, untrusted part of a pump. It replays the recorded
// therapy, takes typed doses, runs a bolus calculator, and carries the injected defects from
// the scenario. dosectl wraps it as a QNX process; the simulator calls it directly.
//
// Nothing in bolusguard trusts this code. That is the point of the split.
#pragma once
#include <array>
#include <cstdint>
#include <vector>

#include "insulin.h"
#include "replay.h"
#include "scenario.h"
#include "wire.h"

namespace bg {

struct OutMsg {
    std::array<unsigned char, 64> bytes{};
    size_t len = 0;
    uint16_t type = 0;
};

struct ControllerProfile {
    int32_t isf_mgdl_per_u = 50;
    int32_t icr_g_per_u = 15;
    int32_t target_mgdl = 110;
    int32_t dia_min = 360;
    int32_t peak_min = 150;
    int32_t heartbeat_ms = 250;
};

class Controller {
public:
    Controller(const Scenario& sc, const Recording& rec, const ControllerProfile& prof, uint32_t session, uint32_t pid);

    // Start (or restart) at therapy minute `now_min` of the window; events before it are skipped.
    void begin(int64_t therapy_ms, int64_t wall_ms);

    // Produce the messages due by now. Process-level actions (crash, kill, sensor, pump faults)
    // are not handled here; `due_process_actions` lists them for the harness.
    void step(int64_t therapy_ms, int64_t wall_ms, std::vector<OutMsg>& out, std::vector<Action>& process_actions);

    void on_verdict(const VerdictReply& r, int64_t therapy_ms);

    bool hung() const { return hung_; }
    uint32_t session() const { return session_; }
    // A reconnect is a new session: bolusguard never lets a HELLO reset an active one.
    void set_session(uint32_t s) { session_ = s; }
    int32_t own_iob_cu(int64_t therapy_ms) const { return ledger_.iob_cu(therapy_ms); }

private:
    int32_t window_minute(int64_t therapy_ms) const;
    OutMsg make_command(CmdKind k, BolusSource src, int32_t amount, int32_t carbs, int32_t bg, int64_t bg_t, int32_t iob,
                        int64_t wall_ms);
    void emit_hello(int64_t wall_ms, std::vector<OutMsg>& out);

    const Scenario& sc_;
    const Recording& rec_;
    ControllerProfile prof_;
    uint32_t session_;
    uint32_t pid_;
    uint32_t seq_ = 0;
    BolusLedger ledger_;
    int64_t window_start_ms_ = 0;
    int32_t last_min_ = -1;       // last window minute processed
    size_t next_action_ = 0;
    int64_t last_hb_wall_ = -1;
    bool hello_sent_ = false;
    bool hung_ = false;
    bool record_suspended_ = false;
    bool need_initial_basal_ = true;
    OutMsg last_cmd_{};
    bool have_last_ = false;
    struct Pending { uint32_t seq; int32_t cu; };
    std::array<Pending, 16> pending_{};
    int n_pending_ = 0;
};

}  // namespace bg
