// Supervisor inputs: HELLO, heartbeats, glucose, controller death, pump status, ack, ticks.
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
// ---------------------------------------------------------------------------------------------
// inputs

void Supervisor::on_hello(const void* buf, size_t len, Clock c) {
    uint16_t type = 0;
    const WireError e = validate(buf, len, &type);
    if (e != WireError::Ok || type != MT_HELLO) {
        log(EventKind::Reject, Rule::Malformed, Severity::Caution, c, 0, 0, "Corrupt HELLO ignored");
        note_malformed(c);
        return;
    }
    HelloMsg m;
    std::memcpy(&m, buf, sizeof m);
    // A HELLO never resets the active session: that would let old command bytes count as new.
    // A restarted controller comes with a fresh session id.
    if (have_session_ && m.session == session_) {
        log(EventKind::Reject, Rule::DuplicateSeq, Severity::Caution, c, static_cast<int32_t>(m.h.seq), 0,
            "Repeated HELLO for the active session ignored; a restart needs a new session");
        return;
    }
    if (m.session == 0) {
        log(EventKind::Reject, Rule::NoSession, Severity::Caution, c, 0, 0, "HELLO with session 0 ignored");
        return;
    }
    const bool was_lost = have_session_ && !controller_ok_;
    have_session_ = true;
    controller_ok_ = true;
    session_ = m.session;
    last_seq_ = m.h.seq;
    last_hb_wall_ = c.wall_ms;
    controller_suspend_ = false;
    holdover_start_ = -1;
    char t[88];
    std::snprintf(t, sizeof t, "Controller session %08x connected (pid %u)", m.session, m.pid);
    log(EventKind::Info, Rule::None, Severity::Info, c, static_cast<int32_t>(m.pid), 0, t);
    if (was_lost) clear(AL_CONTROLLER_LOST, Rule::ControllerDied, c, "Controller back; basal follows its schedule again");
    update_delivery(c);
}

void Supervisor::on_heartbeat(const void* buf, size_t len, Clock c) {
    uint16_t type = 0;
    const WireError e = validate(buf, len, &type);
    if (e != WireError::Ok || type != MT_HEARTBEAT) {
        log(EventKind::Reject, Rule::Malformed, Severity::Caution, c, 0, 0, "Corrupt heartbeat ignored");
        note_malformed(c);
        return;
    }
    HeartbeatMsg m;
    std::memcpy(&m, buf, sizeof m);
    // A heartbeat from a session we have stopped trusting does not restore trust: only a new
    // HELLO (a fresh start of the controller) does.
    if (!controller_session_ok(m.session, m.h.seq)) return;
    if (m.h.seq <= last_seq_) return;
    last_seq_ = m.h.seq;
    last_hb_wall_ = c.wall_ms;
}

void Supervisor::on_cgm(const void* buf, size_t len, Clock c) {
    uint16_t type = 0;
    const WireError e = validate(buf, len, &type);
    if (e != WireError::Ok || type != MT_CGM) {
        log(EventKind::Reject, Rule::Malformed, Severity::Caution, c, 0, 0, "Corrupt glucose sample ignored");
        return;
    }
    CgmMsg m;
    std::memcpy(&m, buf, sizeof m);
    if (n_readings_ && m.sample_ms <= latest_cgm_t()) return;  // old or repeated sample
    if (m.sample_ms > c.therapy_ms + kMin) {
        log(EventKind::Reject, Rule::Malformed, Severity::Caution, c, m.mgdl, 0, "Glucose sample stamped in the future ignored");
        return;
    }
    readings_[rhead_] = Reading{m.sample_ms, m.mgdl};
    rhead_ = (rhead_ + 1) % kReadings;
    if (n_readings_ < kReadings) ++n_readings_;
    recompute_prediction();
    if (sensor_alarm_ && sensor_fresh(c.therapy_ms)) {
        sensor_alarm_ = false;
        clear(AL_SENSOR_LOST, Rule::SensorLost, c, "Glucose readings are back");
    }
    evaluate_low_suspend(c);
    update_delivery(c);
}

void Supervisor::evaluate_low_suspend(Clock c) {
    if (!sensor_fresh(c.therapy_ms)) return;
    const int32_t g = latest_cgm();
    if (!suspended_low_) {
        if (resuspend_lockout_until_ >= 0 && c.therapy_ms < resuspend_lockout_until_) return;
        const bool low = g <= p_.suspend_at_mgdl;
        const bool plow = predicted_ >= 0 && predicted_ <= p_.predicted_suspend_mgdl;
        if (low || plow) {
            suspended_low_ = true;
            suspend_start_ = c.therapy_ms;
            bolus_active_ = false;
            char t[88];
            if (low) {
                std::snprintf(t, sizeof t, "Glucose %d mg/dL at or below %d: insulin suspended", g, p_.suspend_at_mgdl);
                log(EventKind::Delivery, Rule::LowGlucose, Severity::Warning, c, g, p_.suspend_at_mgdl, t);
                raise(AL_LOW_GLUCOSE, Rule::LowGlucose, Severity::Warning, c, "Low glucose alarm raised at %d mg/dL", g);
            } else {
                std::snprintf(t, sizeof t, "Glucose %d falling, %d expected in %d min: insulin suspended", g, predicted_,
                              p_.predict_horizon_min);
                log(EventKind::Delivery, Rule::PredictedLow, Severity::Warning, c, g, predicted_, t);
            }
            push(PumpOp::Stop, 0);  // also cancels any bolus still running
            resync_after_stop_ = true;
            update_delivery(c);
        }
        return;
    }
    if (g <= p_.suspend_at_mgdl && !(alarms_ & AL_LOW_GLUCOSE))
        raise(AL_LOW_GLUCOSE, Rule::LowGlucose, Severity::Warning, c, "Low glucose alarm raised at %d mg/dL", g);
    const int64_t held = c.therapy_ms - suspend_start_;
    if (held >= static_cast<int64_t>(p_.min_suspend_min) * kMin && g >= p_.resume_at_mgdl &&
        (predicted_ < 0 || predicted_ >= p_.resume_at_mgdl)) {
        suspended_low_ = false;
        char t[88];
        std::snprintf(t, sizeof t, "Glucose %d mg/dL and steady after %lld min: basal resumed", g,
                      static_cast<long long>(held / kMin));
        log(EventKind::Delivery, Rule::None, Severity::Info, c, g, 0, t);
        clear(AL_LOW_GLUCOSE, Rule::LowGlucose, c, "Glucose recovered");
        update_delivery(c);
    }
}

void Supervisor::on_controller_died(Clock c) {
    if (!have_session_) return;
    const bool was_ok = controller_ok_;
    controller_ok_ = false;
    if (holdover_start_ < 0) holdover_start_ = c.therapy_ms;
    deaths_wall_[dhead_] = c.wall_ms;
    dhead_ = (dhead_ + 1) % static_cast<int>(deaths_wall_.size());
    if (n_deaths_ < static_cast<int>(deaths_wall_.size())) ++n_deaths_;
    int recent = 0;
    for (int i = 0; i < n_deaths_; ++i)
        if (c.wall_ms - deaths_wall_[i] <= p_.crashloop_window_ms) ++recent;
    restarts_in_window_ = static_cast<uint16_t>(recent);
    if (was_ok) {
        char t[88];
        std::snprintf(t, sizeof t, "Controller gone; holding last basal for up to %d min", p_.holdover_min);
        log(EventKind::Delivery, Rule::ControllerDied, Severity::Warning, c, prescribed_basal_, 0, t);
    }
    raise(AL_CONTROLLER_LOST, Rule::ControllerDied, Severity::Warning, c, "Dose controller stopped running");
    if (recent >= p_.crashloop_limit)
        raise(AL_CRASH_LOOP, Rule::CrashLoop, Severity::Critical, c, "Controller died %d times in %d s: crash loop", recent,
              p_.crashloop_window_ms / 1000);
    // bolus_active_ stays as the pump reports it: the motor does not stop because the controller did.
    update_delivery(c);
}

void Supervisor::on_pump_status(const PumpStatus& s, Clock c) {
    advance_accounting(c);
    if (!s.valid) {
        pump_present_ = false;
        if (!latched_) latch_stop(Rule::PumpUnreachable, c, "Pump not answering; stop sent");
        raise(AL_PUMP_FAULT, Rule::PumpUnreachable, Severity::Critical, c, "Pump not answering");
        return;
    }
    if (!pump_present_) {
        // A restarted driver counts from zero: take its counter as the new baseline. Insulin on
        // board stays as bolusguard booked it. Delivery stays stopped until acknowledged.
        pump_present_ = true;
        commanded_mu_ = s.delivered_total_mu;
        resync_after_stop_ = false;
        log(EventKind::Info, Rule::PumpUnreachable, Severity::Warning, c, 0, 0,
            "Pump driver answering again; delivery stays stopped until a clinician acknowledges");
    }
    // The pump stopped itself (its dead-man, or its stall watchdog): bolusguard did not refresh
    // it in time, so insulin stopped behind its back. Latch and alarm on the rising edge; the
    // pump clears the flag on the next basal command, which only follows an acknowledgement.
    if (s.deadman_tripped && !pump_deadman_seen_) {
        raise(AL_PUMP_FAULT, Rule::PumpDeadman, Severity::Critical, c, "Pump stopped itself: no refresh from bolusguard in time");
        if (!latched_) latch_stop(Rule::PumpDeadman, c, "Pump had stopped on its own; delivery stays stopped");
    }
    pump_deadman_seen_ = s.deadman_tripped;
    last_delivered_mu_ = s.delivered_total_mu;
    // After a stop cancels a bolus part-way, the undelivered rest is no longer authorised.
    if (resync_after_stop_ && s.bolus_remaining_cu == 0) {
        if (s.delivered_total_mu < commanded_mu_) commanded_mu_ = s.delivered_total_mu;
        resync_after_stop_ = false;
    }
    if (s.delivered_total_mu > commanded_mu_ + static_cast<int64_t>(p_.runaway_tol_cu) * 10) {
        const int32_t over_cu = static_cast<int32_t>((s.delivered_total_mu - commanded_mu_) / 10);
        U o(over_cu);
        raise(AL_PUMP_FAULT, Rule::PumpRunaway, Severity::Critical, c, "Pump motor delivered %s more than authorised", o.s);
        if (!latched_) latch_stop(Rule::PumpRunaway, c, "Motor ran past its command by %s; stopped", o.s);
        // Re-sync so one fault does not re-trigger forever.
        commanded_mu_ = s.delivered_total_mu;
    }
    if (s.bolus_remaining_cu == 0) bolus_active_ = false;
    if (s.bolus_remaining_cu > 0) bolus_active_ = true;
}

void Supervisor::on_ack(Clock c) {
    // No pump, no delivery: an acknowledgement cannot clear a stop while the driver is gone.
    if (!pump_present_) {
        log(EventKind::Reject, Rule::PumpUnreachable, Severity::Warning, c, 0, 0,
            "Acknowledgement noted; pump driver still not answering, delivery stays stopped");
        return;
    }
    const bool was = latched_;
    latched_ = false;
    alarms_ &= ~(AL_STOPPED | AL_CRASH_LOOP | AL_SUSPEND_LONG | AL_PUMP_FAULT);
    if (!controller_ok_ && have_session_) holdover_start_ = c.therapy_ms;
    log(EventKind::Clear, Rule::None, Severity::Info, c, 0, 0,
        was ? "Clinician acknowledged the stop; delivery may resume" : "Clinician acknowledged alarms");
    update_delivery(c);
}

void Supervisor::on_tick(Clock c) {
    if (!started_) return;
    // Controller heartbeat deadline (wall clock).
    if (controller_ok_ && c.wall_ms - last_hb_wall_ > p_.heartbeat_deadline_ms) {
        controller_ok_ = false;
        if (holdover_start_ < 0) holdover_start_ = c.therapy_ms;
        char t[88];
        std::snprintf(t, sizeof t, "No heartbeat for %lld ms; controller not trusted, holding basal",
                      static_cast<long long>(c.wall_ms - last_hb_wall_));
        log(EventKind::Delivery, Rule::ControllerSilent, Severity::Warning, c, prescribed_basal_, 0, t);
        raise(AL_CONTROLLER_LOST, Rule::ControllerSilent, Severity::Warning, c, "Dose controller not responding");
    }
    // Holdover expiry (therapy clock).
    if (!controller_ok_ && have_session_ && !latched_ && holdover_start_ >= 0 &&
        c.therapy_ms - holdover_start_ >= static_cast<int64_t>(p_.holdover_min) * kMin) {
        latch_stop(Rule::HoldoverExpired, c, "Controller still gone after %d min of holdover", p_.holdover_min);
    }
    // Sensor freshness.
    if (n_readings_ && !sensor_fresh(c.therapy_ms) && !sensor_alarm_) {
        sensor_alarm_ = true;
        raise(AL_SENSOR_LOST, Rule::SensorLost, Severity::Warning, c, "No glucose reading for %lld min",
              static_cast<long long>((c.therapy_ms - latest_cgm_t()) / kMin));
    }
    // Suspend that has gone on too long: resume and tell someone. Hours without insulin risk
    // ketoacidosis, and a sensor stuck at its floor looks exactly like a long low.
    if (suspended_low_ && c.therapy_ms - suspend_start_ >= static_cast<int64_t>(p_.max_suspend_min) * kMin) {
        suspended_low_ = false;
        resuspend_lockout_until_ = c.therapy_ms + 30 * kMin;
        char t[88];
        std::snprintf(t, sizeof t, "Suspended %d min, the maximum: basal resumed, check glucose by fingerstick",
                      p_.max_suspend_min);
        log(EventKind::Delivery, Rule::SuspendTooLong, Severity::Warning, c, 0, 0, t);
        raise(AL_SUSPEND_LONG, Rule::SuspendTooLong, Severity::Warning, c, "Low suspend reached its time limit");
    }
    update_delivery(c);
}

Deadlines Supervisor::next_deadlines() const {
    Deadlines d;
    if (controller_ok_) d.wall_ms = last_hb_wall_ + p_.heartbeat_deadline_ms + 1;
    int64_t t = -1;
    auto take = [&t](int64_t v) { if (v >= 0 && (t < 0 || v < t)) t = v; };
    if (n_readings_ && !sensor_alarm_) take(latest_cgm_t() + static_cast<int64_t>(p_.cgm_stale_min) * kMin + 1);
    if (!controller_ok_ && have_session_ && !latched_ && holdover_start_ >= 0)
        take(holdover_start_ + static_cast<int64_t>(p_.holdover_min) * kMin);
    if (suspended_low_) take(suspend_start_ + static_cast<int64_t>(p_.max_suspend_min) * kMin);
    d.therapy_ms = t;
    return d;
}

StatusSnapshot Supervisor::snapshot(Clock c) const {
    StatusSnapshot s;
    std::memset(&s, 0, sizeof s);
    s.therapy_ms = c.therapy_ms;
    s.wall_ms = c.wall_ms;
    s.cgm_time_ms = latest_cgm_t();
    s.cgm_mgdl = latest_cgm();
    s.predicted_mgdl = predicted_;
    s.iob_cu = ledger_.iob_cu(c.therapy_ms);
    s.prescribed_basal_cuh = prescribed_basal_;
    s.effective_basal_cuh = effective_basal_;
    s.delivered_total_mu = last_delivered_mu_;
    s.commanded_total_mu = commanded_mu_;
    s.holdover_left_min = -1;
    if (!controller_ok_ && have_session_ && !latched_ && holdover_start_ >= 0) {
        const int64_t left = static_cast<int64_t>(p_.holdover_min) * kMin - (c.therapy_ms - holdover_start_);
        s.holdover_left_min = left > 0 ? static_cast<int32_t>(left / kMin) : 0;
    }
    s.alarms = alarms_;
    s.last_event_id = next_event_id_ - 1;
    s.controller_session = session_;
    s.restarts_in_window = restarts_in_window_;
    s.mode = static_cast<uint8_t>(mode());
    uint8_t f = 0;
    if (controller_ok_) f |= SF_CONTROLLER_OK;
    if (sensor_fresh(c.therapy_ms)) f |= SF_SENSOR_FRESH;
    if (suspended_low_) f |= SF_SUSPENDED_LOW;
    if (latched_) f |= SF_LATCHED;
    if (controller_suspend_) f |= SF_CONTROLLER_SUSPEND;
    if (bolus_active_) f |= SF_BOLUS_ACTIVE;
    s.flags = f;
    s.started_wall_ms = started_wall_;
    return s;
}


}  // namespace bg
