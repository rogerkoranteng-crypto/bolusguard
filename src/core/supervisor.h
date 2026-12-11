// The safety supervisor itself: pure logic, no I/O, no clocks of its own. The QNX process
// (src/apps/bolusguard_main.cpp) feeds it messages, pulses and pump status and applies the pump
// actions it emits; the in-process simulator does the same thing in tests.
//
// Two time bases are passed in on every call:
//   therapy_ms - the patient's clock (glucose, insulin action, suspend durations). In replay it
//                runs faster than real time.
//   wall_ms    - CLOCK_MONOTONIC of the machine. Liveness deadlines (heartbeats, message age)
//                are about the software, so they are always real milliseconds.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

#include "audit.h"
#include "insulin.h"
#include "policy.h"
#include "rules.h"
#include "wire.h"

namespace bg {

struct Clock {
    int64_t therapy_ms;
    int64_t wall_ms;
};

struct PumpStatus {
    bool valid = false;            // false: the pump did not answer
    bool running = false;          // basal motor enabled
    int32_t basal_cuh = 0;
    int32_t bolus_remaining_cu = 0;
    int64_t delivered_total_mu = 0;
    bool deadman_tripped = false;  // pump stopped itself because bolusguard went quiet
};

enum class PumpOp : uint8_t { SetBasal = 1, Bolus = 2, Stop = 3 };
struct PumpAction {
    PumpOp op;
    int32_t value;  // cU/h for SetBasal, cU for Bolus
};

struct Outcome {
    Verdict verdict = Verdict::Reject;
    Rule rule = Rule::None;
    int32_t allowed_cu = 0;
    uint32_t event_id = 0;
    char text[112] = {};
};

struct Deadlines {
    int64_t wall_ms = -1;     // next wall-clock deadline, -1 none
    int64_t therapy_ms = -1;  // next therapy-clock deadline, -1 none
};

// A completed bolus the pump remembers; used to rebuild insulin on board after a restart.
struct BolusRecord {
    int64_t therapy_ms;
    int32_t cu;
};

class Supervisor {
public:
    explicit Supervisor(const Policy& p);

    // Begin supervising. `pump` is the pump's state at start; `history` its recent boluses (the
    // pump keeps these so a restarted supervisor still knows the insulin on board).
    void start(Clock c, const PumpStatus& pump, const BolusRecord* history, int n_history, bool restarted);

    void on_hello(const void* buf, size_t len, Clock c);
    Outcome on_command(const void* buf, size_t len, Clock c);
    void on_heartbeat(const void* buf, size_t len, Clock c);
    void on_cgm(const void* buf, size_t len, Clock c);
    void on_controller_died(Clock c);  // connection dropped, or replaced
    void on_pump_status(const PumpStatus& s, Clock c);
    // Result of applying one PumpAction (0 or an errno). Returns true and fills *refusal when a
    // bolus that was accepted has to be reported as refused instead.
    bool on_pump_result(PumpOp op, int32_t value, int err, Clock c, Outcome* refusal);
    void on_pump_lost(Clock c);
    void on_ack(Clock c);
    void on_tick(Clock c);

    Deadlines next_deadlines() const;

    // Pump actions produced since the last call, in order.
    int take_actions(PumpAction* out, int cap);

    // Audit trail.
    uint32_t last_event_id() const { return next_event_id_ - 1; }
    int events_since(uint32_t since_id, AuditEvent* out, int cap) const;
    StatusSnapshot snapshot(Clock c) const;

    Mode mode() const;
    uint32_t alarms() const { return alarms_; }
    int32_t iob_cu(int64_t therapy_ms) const { return ledger_.iob_cu(therapy_ms); }
    int32_t effective_basal_cuh() const { return effective_basal_; }
    int32_t predicted_mgdl() const { return predicted_; }
    int64_t commanded_total_mu() const { return commanded_mu_; }
    const Policy& policy() const { return p_; }

private:
    struct Reading { int64_t t_ms; int32_t mgdl; };

    Outcome eval_bolus(const CommandMsg& m, Clock c);
    Outcome eval_basal(const CommandMsg& m, Clock c);
    int32_t uncounted_meal_cap(int32_t glucose_mgdl) const;
    Outcome eval_suspend(const CommandMsg& m, Clock c);
    Outcome eval_resume(const CommandMsg& m, Clock c);
    Outcome reject(Rule r, uint32_t seq, Clock c, const char* fmt, ...);
    Outcome veto(Rule r, const CommandMsg& m, Clock c, int32_t limit, const char* fmt, ...);
    Outcome accept(const CommandMsg& m, Clock c, const char* fmt, ...);

    void note_malformed(Clock c);
    void advance_accounting(Clock c);
    void update_delivery(Clock c);
    void latch_stop(Rule why, Clock c, const char* fmt, ...);
    void raise(uint32_t bit, Rule why, Severity sev, Clock c, const char* fmt, ...);
    void clear(uint32_t bit, Rule why, Clock c, const char* fmt, ...);
    uint32_t log(EventKind k, Rule r, Severity sev, Clock c, int32_t a, int32_t b, const char* text);
    void push(PumpOp op, int32_t v);

    bool sensor_fresh(int64_t therapy_ms) const;
    int32_t latest_cgm() const { return n_readings_ ? readings_[(rhead_ - 1 + kReadings) % kReadings].mgdl : -1; }
    int64_t latest_cgm_t() const { return n_readings_ ? readings_[(rhead_ - 1 + kReadings) % kReadings].t_ms : -1; }
    int32_t reading_at(int64_t t_ms) const;  // -1 if no reading within a minute of t_ms
    void recompute_prediction();
    void evaluate_low_suspend(Clock c);
    bool controller_session_ok(uint32_t session, uint32_t seq) const;

    Policy p_;
    BolusLedger ledger_;
    CarbLedger carbs_;
    BolusLedger meal_ledger_;  // uncounted meal boluses, assumed matched by their meal
    RateIntegrator basal_int_;
    DayTotal day_;

    static constexpr int kReadings = 16;
    std::array<Reading, kReadings> readings_{};
    int n_readings_ = 0, rhead_ = 0;
    int32_t predicted_ = -1;
    bool sensor_alarm_ = false;

    // controller
    bool have_session_ = false;
    bool controller_ok_ = false;
    uint32_t session_ = 0;
    uint32_t last_seq_ = 0;
    int64_t last_hb_wall_ = 0;
    bool controller_suspend_ = false;
    int64_t holdover_start_ = -1;  // therapy ms
    std::array<int64_t, 16> deaths_wall_{};
    int n_deaths_ = 0, dhead_ = 0;
    uint16_t restarts_in_window_ = 0;

    // delivery
    int32_t prescribed_basal_ = 0;
    int32_t effective_basal_ = 0;
    bool latched_ = false;
    bool suspended_low_ = false;
    int64_t suspend_start_ = -1;
    int64_t resuspend_lockout_until_ = -1;
    bool bolus_active_ = false;
    bool pump_present_ = true;  // false from pump loss until a status read succeeds again
    bool pump_deadman_seen_ = false;  // last status said the pump had stopped itself
    struct PendingBolus { bool active; int64_t therapy_ms; int32_t cu; int32_t carbs; uint32_t seq; uint32_t event_id; bool meal; };
    PendingBolus pending_{false, 0, 0, 0, 0, 0, false};
    int64_t bolus_started_wall_ = 0;
    int64_t commanded_mu_ = 0;
    int64_t last_delivered_mu_ = 0;
    bool resync_after_stop_ = false;
    bool started_ = false;
    int64_t started_wall_ = 0;

    // message hygiene
    std::array<int64_t, 32> malformed_wall_{};
    int n_malformed_ = 0, mhead_ = 0;

    uint32_t alarms_ = 0;

    // audit ring
    static constexpr int kEvents = 512;
    std::array<AuditEvent, kEvents> events_{};
    uint32_t next_event_id_ = 1;

    static constexpr int kActions = 16;
    std::array<PumpAction, kActions> actions_{};
    int n_actions_ = 0;
};

// "0.3 U", "20 U", "1.25 U": no trailing zeros, always a leading zero.
void format_units(int32_t cu, char* out, size_t cap);

}  // namespace bg
