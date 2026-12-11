// Supervisor: judging bolus, basal, suspend and resume commands.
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
// commands

Outcome Supervisor::on_command(const void* buf, size_t len, Clock c) {
    uint16_t type = 0;
    const WireError e = validate(buf, len, &type);
    if (e != WireError::Ok || type != MT_COMMAND) {
        Outcome o = reject(Rule::Malformed, 0, c, "Command refused: %s",
                           e == WireError::Ok ? "not a command" : wire_error_name(e));
        note_malformed(c);
        return o;
    }
    CommandMsg m;
    std::memcpy(&m, buf, sizeof m);
    if (!have_session_ || m.session != session_)
        return reject(Rule::NoSession, m.h.seq, c, "Command from unknown session %08x refused", m.session);
    if (!controller_ok_)
        return reject(Rule::ControllerLost, m.h.seq, c, "Controller not trusted until it restarts; command refused");
    if (m.h.seq <= last_seq_)
        return reject(Rule::DuplicateSeq, m.h.seq, c, "Command #%u already seen (last #%u); not repeated", m.h.seq, last_seq_);
    last_seq_ = m.h.seq;
    if (m.issued_wall_ms > c.wall_ms + 100)
        return reject(Rule::Expired, m.h.seq, c, "Command stamped %lld ms in the future refused",
                      static_cast<long long>(m.issued_wall_ms - c.wall_ms));
    if (c.wall_ms - m.issued_wall_ms > p_.cmd_max_age_ms)
        return reject(Rule::Expired, m.h.seq, c, "Command arrived %lld ms after it was issued; too old to act on",
                      static_cast<long long>(c.wall_ms - m.issued_wall_ms));
    advance_accounting(c);
    switch (static_cast<CmdKind>(m.kind)) {
        case CmdKind::Bolus: return eval_bolus(m, c);
        case CmdKind::SetBasal: return eval_basal(m, c);
        case CmdKind::Suspend: return eval_suspend(m, c);
        case CmdKind::Resume: return eval_resume(m, c);
    }
    return reject(Rule::Malformed, m.h.seq, c, "Unknown command kind");
}

Outcome Supervisor::eval_bolus(const CommandMsg& m, Clock c) {
    const U amt(m.amount_cu);
    const bool calc = m.source == static_cast<uint8_t>(BolusSource::Calculator);
    const bool fresh = sensor_fresh(c.therapy_ms);
    const int32_t g = fresh ? latest_cgm() : -1;

    if (latched_) return veto(Rule::DeliveryLocked, m, c, 0, "Refused %s bolus: delivery is stopped until acknowledged", amt.s);
    // A controller that keeps dying keeps basal (stopping insulin is its own hazard) but loses
    // the right to bolus until a person has looked at it.
    if (alarms_ & AL_CRASH_LOOP)
        return veto(Rule::CrashLoopBolus, m, c, 0, "Refused %s bolus: controller is crash-looping; basal only until acknowledged",
                    amt.s);
    if (controller_suspend_)
        return veto(Rule::ControllerSuspended, m, c, 0, "Refused %s bolus: the controller has suspended delivery", amt.s);
    // During a low suspend only a meal with its carbs counted in grams may go through, and then
    // the full projection judges it. Corrections, undeclared boluses and meals of uncounted size
    // are refused: bolusguard has already decided glucose is heading low.
    if (suspended_low_ && (m.carbs_g <= 0 || !fresh))
        return veto(Rule::LowSuspendActive, m, c, 0, "Refused %s bolus: insulin suspended for low glucose; only counted meals", amt.s);
    if (bolus_active_) return veto(Rule::BolusInProgress, m, c, 0, "Refused %s bolus: previous bolus still running", amt.s);
    if (m.amount_cu == 0) return accept(m, c, "Zero bolus acknowledged; nothing delivered");

    if (m.amount_cu > p_.max_bolus_cu) {
        const U lim(p_.max_bolus_cu);
        return veto(Rule::MaxBolus, m, c, p_.max_bolus_cu, "Refused %s bolus: above the %s single-bolus limit", amt.s, lim.s);
    }
    if (fresh && g <= p_.bolus_min_bg_mgdl)
        return veto(Rule::GlucoseLow, m, c, p_.bolus_min_bg_mgdl, "Refused %s bolus: glucose is %d mg/dL", amt.s, g);
    if (calc && !fresh)
        return veto(Rule::CgmStale, m, c, 0, "Refused calculated %s bolus: no fresh glucose reading", amt.s);
    if (calc && (m.bg_mgdl < 0 || m.carbs_g < 0))
        return veto(Rule::CalcDisagrees, m, c, 0, "Refused calculated %s bolus: inputs not declared", amt.s);
    if (m.bg_mgdl >= 0) {
        const int64_t age_min = (c.therapy_ms - m.bg_time_ms) / kMin;
        if (m.bg_time_ms > c.therapy_ms + kMin)
            return veto(Rule::BgInputStale, m, c, 0, "Refused %s bolus: its glucose value is stamped in the future", amt.s);
        if (m.bg_time_ms < 0 || age_min > p_.bg_input_max_age_min)
            return veto(Rule::BgInputStale, m, c, p_.bg_input_max_age_min,
                        "Refused %s bolus: it used a glucose value %lld min old", amt.s, static_cast<long long>(age_min));
        const int32_t ref = reading_at(m.bg_time_ms);
        if (ref >= 0 && std::abs(ref - m.bg_mgdl) > p_.bg_match_tol_mgdl)
            return veto(Rule::BgInputMismatch, m, c, ref, "Refused %s bolus: used glucose %d, sensor read %d", amt.s,
                        m.bg_mgdl, ref);
    }
    const int32_t iob = ledger_.iob_cu(c.therapy_ms);
    if (iob + m.amount_cu > p_.max_iob_cu) {
        const U i(iob), lim(p_.max_iob_cu);
        return veto(Rule::IobCap, m, c, p_.max_iob_cu, "Refused %s bolus: %s already active, cap %s", amt.s, i.s, lim.s);
    }
    const int32_t hour = ledger_.sum_since_cu(c.therapy_ms - 60 * kMin);
    if (hour + m.amount_cu > p_.max_bolus_1h_cu) {
        const U h(hour), lim(p_.max_bolus_1h_cu);
        return veto(Rule::HourlyCap, m, c, p_.max_bolus_1h_cu, "Refused %s bolus: %s given in the last hour, cap %s", amt.s,
                    h.s, lim.s);
    }
    const int64_t day_cu = day_.total_mu(c.therapy_ms) / 10;
    if (day_cu + m.amount_cu > p_.max_total_24h_cu) {
        const U d(static_cast<int32_t>(day_cu)), lim(p_.max_total_24h_cu);
        return veto(Rule::DailyCap, m, c, p_.max_total_24h_cu, "Refused %s bolus: %s in 24 h, cap %s", amt.s, d.s, lim.s);
    }
    if (calc) {
        if (m.declared_iob_cu >= 0 && std::abs(m.declared_iob_cu - iob) > p_.iob_tol_cu) {
            const U d(m.declared_iob_cu), mine(iob);
            return veto(Rule::IobMismatch, m, c, iob, "Refused %s bolus: calculator assumed %s on board, actual %s", amt.s,
                        d.s, mine.s);
        }
        int64_t expect = static_cast<int64_t>(m.carbs_g) * 100 / p_.icr_g_per_u +
                         static_cast<int64_t>(m.bg_mgdl - p_.target_mgdl) * 100 / p_.isf_mgdl_per_u - iob;
        if (expect < 0) expect = 0;
        int64_t tol = expect * p_.calc_tol_pct / 100;
        if (tol < p_.calc_tol_cu) tol = p_.calc_tol_cu;
        if (m.amount_cu > expect + tol) {
            const U e(static_cast<int32_t>(expect));
            return veto(Rule::CalcDisagrees, m, c, static_cast<int32_t>(expect),
                        "Refused %s bolus: independent check gives %s", amt.s, e.s);
        }
    }

    // Projected glucose after this bolus. bolusguard cannot see food, so it needs to be told:
    //   grams declared         -> those grams count (plus carbs still absorbing)
    //   kCarbsUncountedMeal    -> an explicit "meal of uncounted size": allowed only from a safe
    //                              starting glucose, under a cap, and judged as if the bolus covers
    //                              its own meal, so only insulin already on board is held against it
    //   kCarbsUndeclared       -> no food: judged as a correction
    const int32_t ref = g >= 0 ? g : m.bg_mgdl;
    // Insulin with no food booked against it: everything on board minus the part of uncounted
    // meal boluses still matched by carbs that have not been absorbed yet.
    const int32_t iob_unmatched = iob - meal_ledger_.matched_cu(c.therapy_ms, p_.carb_absorb_min);
    const int64_t cob = carbs_.cob_g(c.therapy_ms);
    const int64_t isf = p_.isf_mgdl_per_u;
    if (m.carbs_g == kCarbsUncountedMeal) {
        if (!fresh)
            return veto(Rule::CgmStale, m, c, 0, "Refused %s meal bolus: carbs not counted and no fresh glucose", amt.s);
        if (g < p_.meal_min_bg_mgdl)
            return veto(Rule::MealBelowThreshold, m, c, p_.meal_min_bg_mgdl,
                        "Refused %s meal bolus: glucose %d is under %d; count the carbs", amt.s, g, p_.meal_min_bg_mgdl);
        // Without a carb count the allowed size grows with glucose: a quarter of the cap at the
        // meal threshold, the full cap from uncounted_full_cap_bg_mgdl. A tenfold entry error at
        // normal glucose then needs a carb count to go through.
        const int32_t lim_cu = uncounted_meal_cap(g);
        if (m.amount_cu > lim_cu) {
            const U lim(lim_cu);
            return veto(Rule::MealUncountedCap, m, c, lim_cu,
                        "Refused %s meal bolus: above %s at %d mg/dL without a carb count", amt.s, lim.s, g);
        }
        const int64_t proj = g + cob * isf / p_.icr_g_per_u - static_cast<int64_t>(iob_unmatched) * isf / 100;
        if (proj < p_.projected_floor_mgdl) {
            const U i(iob_unmatched);
            return veto(Rule::ProjectedLow, m, c, static_cast<int32_t>(proj),
                        "Refused %s meal bolus: %s still on board would take glucose %d below %d", amt.s, i.s, g,
                        p_.projected_floor_mgdl);
        }
    } else if (ref < 0) {
        // Correction or undeclared bolus with no sensor and no glucose declared: nothing to judge.
        if (m.carbs_g <= 0)
            return veto(Rule::CgmStale, m, c, 0, "Refused %s bolus: no glucose reading and none declared", amt.s);
    } else if (ref >= 0) {
        // With the sensor down a declared glucose is taken on trust (docs/HAZARDS.md), but a
        // correction may not be larger than that glucose itself supports.
        if (!fresh && m.carbs_g <= 0) {
            int64_t expect = static_cast<int64_t>(ref - p_.target_mgdl) * 100 / p_.isf_mgdl_per_u - iob_unmatched;
            if (expect < 0) expect = 0;
            int64_t tol = expect * p_.calc_tol_pct / 100;
            if (tol < p_.calc_tol_cu) tol = p_.calc_tol_cu;
            if (m.amount_cu > expect + tol) {
                const U e(static_cast<int32_t>(expect));
                return veto(Rule::CalcDisagrees, m, c, static_cast<int32_t>(expect),
                            "Refused %s correction: declared glucose %d supports about %s (sensor down)", amt.s, ref, e.s);
            }
        }
        const int64_t carbs = (m.carbs_g > 0 ? m.carbs_g : 0) + cob;
        const int64_t proj = ref + carbs * isf / p_.icr_g_per_u - static_cast<int64_t>(iob_unmatched + m.amount_cu) * isf / 100;
        if (proj < p_.projected_floor_mgdl) {
            const char* what = m.carbs_g == kCarbsUndeclared ? "bolus with no carbs declared" : "bolus";
            if (proj < 40)
                return veto(Rule::ProjectedLow, m, c, static_cast<int32_t>(proj),
                            "Refused %s %s: glucose %d would fall below 40 mg/dL", amt.s, what, ref);
            return veto(Rule::ProjectedLow, m, c, static_cast<int32_t>(proj),
                        "Refused %s %s: glucose %d would fall to about %lld mg/dL", amt.s, what, ref,
                        static_cast<long long>(proj));
        }
    }
    // Book it, then ask the pump. If the pump refuses, on_pump_result() takes the booking back
    // and the controller is told the bolus was refused (bolusguard_main applies the action before
    // it replies).
    ledger_.add(c.therapy_ms, m.amount_cu);
    // An uncounted meal bolus is assumed to match its own meal over its whole action, the way
    // pump bolus calculators leave meal insulin out of the correction arithmetic. Its insulin is
    // kept in a second ledger so projections can leave it out; the hard limits (on board, hourly,
    // daily) still count all of it.
    const int32_t booked_carbs = m.carbs_g > 0 ? m.carbs_g : 0;
    if (booked_carbs > 0) carbs_.add(c.therapy_ms, booked_carbs);
    if (m.carbs_g == kCarbsUncountedMeal) meal_ledger_.add(c.therapy_ms, m.amount_cu);
    commanded_mu_ += static_cast<int64_t>(m.amount_cu) * 10;
    day_.add(c.therapy_ms, static_cast<int64_t>(m.amount_cu) * 10);
    bolus_active_ = true;
    bolus_started_wall_ = c.wall_ms;
    pending_ = PendingBolus{true, c.therapy_ms, m.amount_cu, booked_carbs, m.h.seq, 0, m.carbs_g == kCarbsUncountedMeal};
    push(PumpOp::Bolus, m.amount_cu);
    const U i(iob + m.amount_cu);
    Outcome o = accept(m, c, "Delivering %s bolus; %s on board after", amt.s, i.s);
    pending_.event_id = o.event_id;
    return o;
}

int32_t Supervisor::uncounted_meal_cap(int32_t g) const {
    const int32_t lo = p_.meal_min_bg_mgdl, hi = p_.uncounted_full_cap_bg_mgdl;
    if (g >= hi || hi <= lo) return p_.max_uncounted_meal_cu;
    const int64_t quarter = p_.max_uncounted_meal_cu / 4;
    const int64_t cap = quarter + (static_cast<int64_t>(p_.max_uncounted_meal_cu) - quarter) * (g - lo) / (hi - lo);
    return static_cast<int32_t>(cap < 0 ? 0 : cap);
}

Outcome Supervisor::eval_basal(const CommandMsg& m, Clock c) {
    char r[24];
    format_units(m.amount_cu, r, sizeof r);
    if (latched_) return veto(Rule::DeliveryLocked, m, c, 0, "Refused basal %s/h: delivery is stopped until acknowledged", r);
    if (m.amount_cu > p_.max_basal_cuh) {
        char lim[24];
        format_units(p_.max_basal_cuh, lim, sizeof lim);
        return veto(Rule::MaxBasal, m, c, p_.max_basal_cuh, "Refused basal %s/h: above the %s/h limit; keeping current rate", r,
                    lim);
    }
    prescribed_basal_ = m.amount_cu;
    update_delivery(c);
    if (suspended_low_) return accept(m, c, "Basal %s/h noted; held while glucose is low", r);
    if (controller_suspend_) return accept(m, c, "Basal %s/h noted; delivery suspended by the controller", r);
    return accept(m, c, "Basal set to %s/h", r);
}

Outcome Supervisor::eval_suspend(const CommandMsg& m, Clock c) {
    controller_suspend_ = true;
    update_delivery(c);
    return accept(m, c, "Controller suspended insulin delivery");
}

Outcome Supervisor::eval_resume(const CommandMsg& m, Clock c) {
    if (latched_) return veto(Rule::DeliveryLocked, m, c, 0, "Resume refused: delivery is stopped until acknowledged");
    if (suspended_low_) {
        const int32_t g = latest_cgm();
        return veto(Rule::ResumeRefused, m, c, g, "Resume refused: glucose %d mg/dL, bolusguard holds the suspend", g);
    }
    controller_suspend_ = false;
    update_delivery(c);
    return accept(m, c, "Controller resumed delivery");
}


}  // namespace bg
