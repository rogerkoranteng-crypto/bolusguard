#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "supervisor.h"
#include "supervisor_detail.h"

namespace bg {

using detail::kMin;
using detail::U;
using detail::vfmt;
void format_units(int32_t cu, char* out, size_t cap) {
    const bool neg = cu < 0;
    const int32_t a = neg ? -cu : cu;
    const int32_t whole = a / 100, frac = a % 100;
    if (frac == 0)
        std::snprintf(out, cap, "%s%d U", neg ? "-" : "", whole);
    else if (frac % 10 == 0)
        std::snprintf(out, cap, "%s%d.%d U", neg ? "-" : "", whole, frac / 10);
    else
        std::snprintf(out, cap, "%s%d.%02d U", neg ? "-" : "", whole, frac);
}

Supervisor::Supervisor(const Policy& p) : p_(p) {
    ledger_.configure(p.dia_min, p.peak_min);
    meal_ledger_.configure(p.dia_min, p.peak_min);
    carbs_.configure(p.carb_absorb_min);
}

// ---------------------------------------------------------------------------------------------
// lifecycle

void Supervisor::start(Clock c, const PumpStatus& pump, const BolusRecord* history, int n_history, bool restarted) {
    started_ = true;
    started_wall_ = c.wall_ms;
    basal_int_.reset(c.therapy_ms);
    ledger_.clear();
    meal_ledger_.clear();  // after a restart all rebuilt insulin counts as unmatched (cautious)
    for (int i = 0; i < n_history; ++i)
        if (history[i].therapy_ms > c.therapy_ms - static_cast<int64_t>(p_.dia_min) * kMin)
            ledger_.add(history[i].therapy_ms, history[i].cu);
    // Start the commanded-insulin count from what the motor has already done.
    commanded_mu_ = pump.delivered_total_mu;
    last_delivered_mu_ = pump.delivered_total_mu;
    prescribed_basal_ = 0;
    effective_basal_ = 0;
    if (restarted) {
        char t[88];
        std::snprintf(t, sizeof t, "Supervisor restarted; insulin on board rebuilt from %d pump record%s", n_history, n_history == 1 ? "" : "s");
        log(EventKind::Alarm, Rule::SupervisorRestarted, Severity::Warning, c, n_history, 0, t);
    } else {
        log(EventKind::Info, Rule::None, Severity::Info, c, 0, 0, "Supervisor started; delivery held until the controller connects");
    }
    pump_deadman_seen_ = pump.deadman_tripped;  // already reported here, not again as a new trip
    if (pump.deadman_tripped)
        log(EventKind::Alarm, Rule::PumpDeadman, Severity::Warning, c, 0, 0,
            "Pump had stopped itself while no supervisor was refreshing it");
    if (!pump.valid) latch_stop(Rule::PumpUnreachable, c, "Pump did not answer at start; delivery stopped");
    push(PumpOp::SetBasal, 0);
}

// ---------------------------------------------------------------------------------------------
// helpers

uint32_t Supervisor::log(EventKind k, Rule r, Severity sev, Clock c, int32_t a, int32_t b, const char* text) {
    AuditEvent& e = events_[next_event_id_ % kEvents];
    std::memset(&e, 0, sizeof e);
    e.id = next_event_id_++;
    e.kind = static_cast<uint16_t>(k);
    e.rule = static_cast<uint16_t>(r);
    e.therapy_ms = c.therapy_ms;
    e.wall_ms = c.wall_ms;
    e.a = a;
    e.b = b;
    e.c = sensor_fresh(c.therapy_ms) ? latest_cgm() : -1;
    e.mode = static_cast<uint8_t>(mode());
    e.severity = static_cast<uint8_t>(sev);
    std::snprintf(e.text, sizeof e.text, "%s", text);
    return e.id;
}

void Supervisor::push(PumpOp op, int32_t v) {
    if (n_actions_ < kActions) {
        actions_[n_actions_++] = PumpAction{op, v};
    } else {
        // Queue full means the runtime stopped draining us: the only safe action left is Stop.
        actions_[kActions - 1] = PumpAction{PumpOp::Stop, 0};
    }
}

int Supervisor::take_actions(PumpAction* out, int cap) {
    const int n = n_actions_ < cap ? n_actions_ : cap;
    for (int i = 0; i < n; ++i) out[i] = actions_[i];
    for (int i = n; i < n_actions_; ++i) actions_[i - n] = actions_[i];
    n_actions_ -= n;
    return n;
}

int Supervisor::events_since(uint32_t since_id, AuditEvent* out, int cap) const {
    uint32_t first = since_id + 1;
    const uint32_t last = next_event_id_ - 1;
    if (last >= static_cast<uint32_t>(kEvents) && first <= last - kEvents) first = last - kEvents + 1;
    int n = 0;
    for (uint32_t id = first; id <= last && n < cap; ++id) out[n++] = events_[id % kEvents];
    return n;
}

Mode Supervisor::mode() const {
    if (!started_) return Mode::Starting;
    if (latched_) return Mode::Stopped;
    if (suspended_low_) return Mode::LowSuspend;
    if (!controller_ok_) return have_session_ ? Mode::Holdover : Mode::Starting;
    return Mode::Running;
}

bool Supervisor::sensor_fresh(int64_t therapy_ms) const {
    if (!n_readings_) return false;
    return therapy_ms - latest_cgm_t() <= static_cast<int64_t>(p_.cgm_stale_min) * kMin;
}

int32_t Supervisor::reading_at(int64_t t_ms) const {
    // The reading the sensor was showing at t_ms: the latest one at or before it (plus a minute of
    // clock slack). If t_ms is after our newest reading, the sensor feed may simply not have
    // delivered that sample to us yet, so there is nothing to compare against (-1).
    for (int i = 0; i < n_readings_; ++i) {
        const Reading& r = readings_[(rhead_ - 1 - i + kReadings) % kReadings];
        if (r.t_ms <= t_ms + kMin) {
            if (i == 0 && t_ms - r.t_ms > kMin) return -1;  // newer than anything we have
            return t_ms - r.t_ms <= static_cast<int64_t>(p_.cgm_stale_min) * kMin ? r.mgdl : -1;
        }
    }
    return -1;
}

void Supervisor::recompute_prediction() {
    // Least-squares slope over the readings in the last 40 minutes (3 readings on a 15-minute
    // sensor, 8 on a 5-minute one), projected predict_horizon_min ahead.
    if (n_readings_ == 0) { predicted_ = -1; return; }
    const int64_t tl = latest_cgm_t();
    double sx = 0, sy = 0, sxx = 0, sxy = 0;
    int n = 0;
    int64_t span = 0;
    for (int i = 0; i < n_readings_; ++i) {
        const Reading& r = readings_[(rhead_ - 1 - i + kReadings) % kReadings];
        const int64_t age = tl - r.t_ms;
        if (age > 40 * kMin) break;
        const double x = -static_cast<double>(age) / kMin;
        sx += x; sy += r.mgdl; sxx += x * x; sxy += x * r.mgdl;
        ++n;
        span = age;
    }
    const int32_t cur = latest_cgm();
    if (n < 2 || span < 10 * kMin) { predicted_ = cur; return; }
    const double den = n * sxx - sx * sx;
    if (den == 0) { predicted_ = cur; return; }
    double slope = (n * sxy - sx * sy) / den;  // mg/dL per minute
    if (slope > 10) slope = 10;
    if (slope < -10) slope = -10;
    double pred = cur + slope * p_.predict_horizon_min;
    if (pred < 20) pred = 20;
    if (pred > 600) pred = 600;
    predicted_ = static_cast<int32_t>(pred + (pred >= 0 ? 0.5 : -0.5));
}

void Supervisor::advance_accounting(Clock c) {
    const int64_t mu = basal_int_.advance(c.therapy_ms, effective_basal_);
    commanded_mu_ += mu;
    day_.add(c.therapy_ms, mu);
}

// Work out what the pump should be doing and tell it when that changes.
void Supervisor::update_delivery(Clock c) {
    advance_accounting(c);
    const bool holdover_live =
        !controller_ok_ && have_session_ && holdover_start_ >= 0 &&
        c.therapy_ms - holdover_start_ < static_cast<int64_t>(p_.holdover_min) * kMin;
    int32_t want = prescribed_basal_;
    if (latched_ || suspended_low_ || controller_suspend_) want = 0;
    else if (!controller_ok_ && !holdover_live) want = 0;
    if (want != effective_basal_) {
        effective_basal_ = want;
        push(PumpOp::SetBasal, want);
    }
}

void Supervisor::latch_stop(Rule why, Clock c, const char* fmt, ...) {
    char t[88];
    va_list ap;
    va_start(ap, fmt);
    vfmt(t, sizeof t, fmt, ap);
    va_end(ap);
    const bool was = latched_;
    latched_ = true;
    bolus_active_ = false;
    advance_accounting(c);
    effective_basal_ = 0;
    push(PumpOp::Stop, 0);
    resync_after_stop_ = true;
    alarms_ |= AL_STOPPED;
    log(EventKind::Delivery, why, Severity::Critical, c, 0, 0, t);
    if (!was) log(EventKind::Alarm, why, Severity::Critical, c, 0, 0, "Insulin delivery stopped; clinician must check the patient and acknowledge");
}

void Supervisor::raise(uint32_t bit, Rule why, Severity sev, Clock c, const char* fmt, ...) {
    if (alarms_ & bit) return;
    alarms_ |= bit;
    char t[88];
    va_list ap;
    va_start(ap, fmt);
    vfmt(t, sizeof t, fmt, ap);
    va_end(ap);
    log(EventKind::Alarm, why, sev, c, 0, 0, t);
}

void Supervisor::clear(uint32_t bit, Rule why, Clock c, const char* fmt, ...) {
    if (!(alarms_ & bit)) return;
    alarms_ &= ~bit;
    char t[88];
    va_list ap;
    va_start(ap, fmt);
    vfmt(t, sizeof t, fmt, ap);
    va_end(ap);
    log(EventKind::Clear, why, Severity::Info, c, 0, 0, t);
}

Outcome Supervisor::reject(Rule r, uint32_t seq, Clock c, const char* fmt, ...) {
    Outcome o;
    o.verdict = Verdict::Reject;
    o.rule = r;
    va_list ap;
    va_start(ap, fmt);
    vfmt(o.text, sizeof o.text, fmt, ap);
    va_end(ap);
    o.event_id = log(EventKind::Reject, r, Severity::Caution, c, static_cast<int32_t>(seq), 0, o.text);
    return o;
}

Outcome Supervisor::veto(Rule r, const CommandMsg& m, Clock c, int32_t limit, const char* fmt, ...) {
    Outcome o;
    o.verdict = Verdict::Veto;
    o.rule = r;
    va_list ap;
    va_start(ap, fmt);
    vfmt(o.text, sizeof o.text, fmt, ap);
    va_end(ap);
    o.event_id = log(EventKind::Veto, r, Severity::Caution, c, m.amount_cu, limit, o.text);
    events_[o.event_id % kEvents].cmd_kind = m.kind;
    return o;
}

Outcome Supervisor::accept(const CommandMsg& m, Clock c, const char* fmt, ...) {
    Outcome o;
    o.verdict = Verdict::Accept;
    o.rule = Rule::None;
    o.allowed_cu = m.amount_cu;
    va_list ap;
    va_start(ap, fmt);
    vfmt(o.text, sizeof o.text, fmt, ap);
    va_end(ap);
    o.event_id = log(EventKind::Accept, Rule::None, Severity::Info, c, m.amount_cu, 0, o.text);
    events_[o.event_id % kEvents].cmd_kind = m.kind;
    return o;
}

void Supervisor::note_malformed(Clock c) {
    malformed_wall_[mhead_] = c.wall_ms;
    mhead_ = (mhead_ + 1) % static_cast<int>(malformed_wall_.size());
    if (n_malformed_ < static_cast<int>(malformed_wall_.size())) ++n_malformed_;
    int recent = 0;
    for (int i = 0; i < n_malformed_; ++i)
        if (c.wall_ms - malformed_wall_[i] <= p_.malformed_window_ms) ++recent;
    if (recent >= p_.malformed_limit && !latched_) {
        controller_ok_ = false;
        latch_stop(Rule::MalformedBurst, c, "%d corrupt messages in %d s; controller not trusted", recent,
                   p_.malformed_window_ms / 1000);
    }
}

bool Supervisor::controller_session_ok(uint32_t session, uint32_t seq) const {
    (void)seq;
    return have_session_ && controller_ok_ && session == session_;
}


// The runtime reports what the pump said to each action. A refused bolus is taken back out of
// every account it was booked into, so a later motor fault cannot hide inside it.
bool Supervisor::on_pump_result(PumpOp op, int32_t value, int err, Clock c, Outcome* refusal) {
    if (err == 0) {
        if (op == PumpOp::Bolus) pending_.active = false;
        return false;
    }
    if (op == PumpOp::Bolus && pending_.active && pending_.cu == value) {
        pending_.active = false;
        ledger_.remove(pending_.therapy_ms, pending_.cu);
        if (pending_.carbs > 0) carbs_.remove(pending_.therapy_ms, pending_.carbs);
        if (pending_.meal) meal_ledger_.remove(pending_.therapy_ms, pending_.cu);
        commanded_mu_ -= static_cast<int64_t>(pending_.cu) * 10;
        day_.add(pending_.therapy_ms, -static_cast<int64_t>(pending_.cu) * 10);
        bolus_active_ = false;
        const U amt(value);
        const char* why = err == 16 ? "a bolus is still running" : err == 28 ? "reservoir too low" : err == 22 ? "motor not ready" : "driver error";
        Outcome o;
        o.verdict = Verdict::Veto;
        o.rule = Rule::PumpRefused;
        std::snprintf(o.text, sizeof o.text, "Pump refused the %s bolus (%s); nothing delivered", amt.s, why);
        // Rewrite the audit record of the acceptance in place, so the trail never shows a bolus
        // as delivered that the pump turned down.
        AuditEvent& e = events_[pending_.event_id % kEvents];
        if (e.id == pending_.event_id && pending_.event_id != 0) {
            e.kind = static_cast<uint16_t>(EventKind::Veto);
            e.rule = static_cast<uint16_t>(Rule::PumpRefused);
            e.severity = static_cast<uint8_t>(Severity::Warning);
            e.b = err;
            std::snprintf(e.text, sizeof e.text, "%.*s", static_cast<int>(sizeof e.text - 1), o.text);  // audit text is 88 bytes; cut, as log() does
            o.event_id = e.id;
        } else {
            o.event_id = log(EventKind::Veto, Rule::PumpRefused, Severity::Warning, c, value, err, o.text);
            events_[o.event_id % kEvents].cmd_kind = static_cast<uint16_t>(CmdKind::Bolus);
        }
        if (refusal) *refusal = o;
        return true;
    }
    // A refused stop or basal change: delivery state is no longer known.
    raise(AL_PUMP_FAULT, Rule::PumpUnreachable, Severity::Critical, c, "Pump refused a %s command (error %d)",
          op == PumpOp::Stop ? "stop" : "basal", err);
    if (!latched_ && op != PumpOp::Stop) latch_stop(Rule::PumpUnreachable, c, "Pump refused a basal change; stop sent");
    return false;
}

// The pump driver process is gone (QNX: _PULSE_CODE_COIDDEATH on our connection to it).
void Supervisor::on_pump_lost(Clock c) {
    pump_present_ = false;
    raise(AL_PUMP_FAULT, Rule::PumpUnreachable, Severity::Critical, c, "Pump driver stopped running");
    if (!latched_) latch_stop(Rule::PumpUnreachable, c, "Pump driver gone; delivery state unknown, treated as stopped");
}

}  // namespace bg
