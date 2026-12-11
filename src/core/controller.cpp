#include "controller.h"

#include <cstring>

namespace bg {

Controller::Controller(const Scenario& sc, const Recording& rec, const ControllerProfile& prof, uint32_t session,
                       uint32_t pid)
    : sc_(sc), rec_(rec), prof_(prof), session_(session), pid_(pid) {
    ledger_.configure(prof.dia_min, prof.peak_min);
    window_start_ms_ = static_cast<int64_t>(sc.start_min) * 60000;
}

int32_t Controller::window_minute(int64_t therapy_ms) const {
    const int64_t d = therapy_ms - window_start_ms_;
    return static_cast<int32_t>(d >= 0 ? d / 60000 : -1 - (-d - 1) / 60000);  // floor
}

void Controller::begin(int64_t therapy_ms, int64_t wall_ms) {
    (void)wall_ms;
    int32_t m = window_minute(therapy_ms);
    if (m < 0) m = 0;
    // Skip what happened while we were not running: a restarted controller does not replay
    // stale doses.
    last_min_ = m - 1;
    next_action_ = 0;
    while (next_action_ < sc_.actions.size() && sc_.actions[next_action_].minute < m) ++next_action_;
    hello_sent_ = false;
    hung_ = false;
    last_hb_wall_ = -1;
    need_initial_basal_ = true;
}

void Controller::emit_hello(int64_t wall_ms, std::vector<OutMsg>& out) {
    OutMsg o;
    HelloMsg h;
    std::memset(&h, 0, sizeof h);
    h.started_wall_ms = wall_ms;
    h.session = session_;
    h.pid = pid_;
    seal(h.h, MT_HELLO, ++seq_, sizeof h);
    std::memcpy(o.bytes.data(), &h, sizeof h);
    o.len = sizeof h;
    o.type = MT_HELLO;
    out.push_back(o);
    hello_sent_ = true;
}

OutMsg Controller::make_command(CmdKind k, BolusSource src, int32_t amount, int32_t carbs, int32_t bg, int64_t bg_t,
                                int32_t iob, int64_t wall_ms) {
    CommandMsg m;
    std::memset(&m, 0, sizeof m);
    m.issued_wall_ms = wall_ms;
    m.bg_time_ms = bg_t;
    m.session = session_;
    m.kind = static_cast<uint8_t>(k);
    m.source = static_cast<uint8_t>(src);
    m.amount_cu = amount;
    m.carbs_g = carbs;
    m.bg_mgdl = bg;
    m.declared_iob_cu = iob;
    seal(m.h, MT_COMMAND, ++seq_, sizeof m);
    OutMsg o;
    std::memcpy(o.bytes.data(), &m, sizeof m);
    o.len = sizeof m;
    o.type = MT_COMMAND;
    if (k == CmdKind::Bolus && n_pending_ < static_cast<int>(pending_.size())) pending_[n_pending_++] = Pending{m.h.seq, amount};
    last_cmd_ = o;
    have_last_ = true;
    return o;
}

void Controller::on_verdict(const VerdictReply& r, int64_t therapy_ms) {
    for (int i = 0; i < n_pending_; ++i) {
        if (pending_[i].seq != r.seq) continue;
        if (r.verdict == static_cast<uint16_t>(Verdict::Accept)) ledger_.add(therapy_ms, pending_[i].cu);
        pending_[i] = pending_[--n_pending_];
        return;
    }
}

void Controller::step(int64_t therapy_ms, int64_t wall_ms, std::vector<OutMsg>& out, std::vector<Action>& proc) {
    if (hung_) return;
    if (!hello_sent_) emit_hello(wall_ms, out);

    const int32_t now_min = window_minute(therapy_ms);
    if (now_min < 0) {  // the window has not started yet: stay connected, do nothing else
        if (last_hb_wall_ < 0 || wall_ms - last_hb_wall_ >= prof_.heartbeat_ms) {
            HeartbeatMsg h;
            std::memset(&h, 0, sizeof h);
            h.sent_wall_ms = wall_ms;
            h.session = session_;
            seal(h.h, MT_HEARTBEAT, ++seq_, sizeof h);
            OutMsg o;
            std::memcpy(o.bytes.data(), &h, sizeof h);
            o.len = sizeof h;
            o.type = MT_HEARTBEAT;
            out.push_back(o);
            last_hb_wall_ = wall_ms;
        }
        return;
    }

    // On (re)start, set the basal the record has in force at this moment.
    if (need_initial_basal_ && sc_.replay_doses) {
        const int idx = rec_.index_at(sc_.start_min + now_min);
        const bool row_sets_basal = idx >= 0 && rec_.rows[idx].minute == sc_.start_min + now_min && rec_.rows[idx].basal_cuh >= 0;
        const int32_t b = row_sets_basal ? -1 : rec_.basal_at(sc_.start_min + now_min);
        if (b >= 0) out.push_back(make_command(CmdKind::SetBasal, BolusSource::None, b, -1, -1, -1, -1, wall_ms));
    }
    need_initial_basal_ = false;

    // Recorded therapy: boluses and basal changes the ward actually gave.
    if (sc_.replay_doses) {
        for (int32_t m = last_min_ + 1; m <= now_min; ++m) {
            const int32_t rm = sc_.start_min + m;
            const int idx = rec_.index_at(rm);
            if (idx < 0 || rec_.rows[idx].minute != rm) continue;
            const ReplayRow& row = rec_.rows[idx];
            // The record's "temporarily suspend insulin delivery" sits in the basal column and is
            // followed by boluses, so it is a basal suspension: replayed as basal 0 until the next
            // basal entry.
            if (row.suspend) out.push_back(make_command(CmdKind::SetBasal, BolusSource::None, 0, -1, -1, -1, -1, wall_ms));
            if (row.basal_cuh >= 0) {
                out.push_back(make_command(CmdKind::SetBasal, BolusSource::None, row.basal_cuh, -1, -1, -1, -1, wall_ms));
            }
            if (row.bolus_cu > 0) {
                int32_t sm = 0;
                const int32_t g = rec_.cgm_at(rm, &sm);
                // The dataset defines CSII bolus as insulin given before a meal; the grams were not recorded.
                out.push_back(make_command(CmdKind::Bolus, BolusSource::Manual, row.bolus_cu, kCarbsUncountedMeal, g,
                                           static_cast<int64_t>(sm) * 60000, ledger_.iob_cu(therapy_ms), wall_ms));
            }
        }
    }

    last_min_ = now_min;

    // Injected actions.
    while (next_action_ < sc_.actions.size() && sc_.actions[next_action_].minute <= now_min) {
        const Action& a = sc_.actions[next_action_++];
        const int32_t rm = sc_.start_min + a.minute;
        int32_t sm = 0;
        const int32_t g = rec_.cgm_at(rm, &sm);
        const int64_t gt = static_cast<int64_t>(sm) * 60000;
        switch (a.kind) {
            case ActKind::TypeBolus: {
                const int32_t cu = parse_dose_text(a.text, sc_.parser, sc_.locale_decimal);
                if (cu > 0)
                    out.push_back(make_command(CmdKind::Bolus, BolusSource::Manual, cu, a.carbs, g, gt,
                                               ledger_.iob_cu(therapy_ms), wall_ms));
                break;
            }
            case ActKind::TypeBasal: {
                const int32_t cuh = parse_dose_text(a.text, sc_.parser, sc_.locale_decimal);
                if (cuh >= 0) out.push_back(make_command(CmdKind::SetBasal, BolusSource::None, cuh, -1, -1, -1, -1, wall_ms));
                break;
            }
            case ActKind::Bolus:
                out.push_back(make_command(CmdKind::Bolus, BolusSource::Manual, a.value, kCarbsUncountedMeal, g, gt, ledger_.iob_cu(therapy_ms),
                                           wall_ms));
                break;
            case ActKind::CalcBolus: {
                int32_t bg = g;
                int64_t bt = gt;
                if (sc_.calc_fault == CalcFault::StaleBg) {
                    // Re-created from FDA recall Z-1553-2020: the calculator suggests a bolus from a
                    // glucose value more than 10 minutes old. Here it keeps using one from 45 min ago.
                    int32_t old_m = 0;
                    bg = rec_.cgm_at(rm - 45, &old_m);
                    bt = static_cast<int64_t>(old_m) * 60000;
                }
                int32_t iob = ledger_.iob_cu(therapy_ms);
                // Re-created from FDA recall Z-2164/2165-2020: the calculator stops subtracting
                // insulin on board.
                if (sc_.calc_fault == CalcFault::IgnoreIob) iob = 0;
                int64_t cu = static_cast<int64_t>(a.value) * 100 / prof_.icr_g_per_u +
                             static_cast<int64_t>(bg - prof_.target_mgdl) * 100 / prof_.isf_mgdl_per_u - iob;
                if (cu < 0) cu = 0;
                cu = (cu / 5) * 5;  // 0.05 U steps
                if (cu > 0)
                    out.push_back(make_command(CmdKind::Bolus, BolusSource::Calculator, static_cast<int32_t>(cu), a.value, bg, bt,
                                               iob, wall_ms));
                break;
            }
            case ActKind::Suspend:
                out.push_back(make_command(CmdKind::Suspend, BolusSource::None, 0, -1, -1, -1, -1, wall_ms));
                break;
            case ActKind::Resume:
                out.push_back(make_command(CmdKind::Resume, BolusSource::None, 0, -1, -1, -1, -1, wall_ms));
                break;
            case ActKind::Retransmit:
                // Re-created from FDA recall Z-0347-2020 (communication interruption after a bolus):
                // the link layer resends the last command unchanged.
                if (have_last_) out.push_back(last_cmd_);
                break;
            case ActKind::Corrupt:
                for (int i = 0; i < a.value; ++i) {
                    OutMsg o = make_command(CmdKind::Bolus, BolusSource::Manual, 50, -1, g, gt, -1, wall_ms);
                    o.bytes[40 + (i % 4)] ^= 0x5A;  // flip bits in amount_cu after sealing
                    n_pending_ = n_pending_ > 0 ? n_pending_ - 1 : 0;
                    out.push_back(o);
                }
                break;
            case ActKind::Hang:
                hung_ = true;
                return;
            default:
                proc.push_back(a);
                break;
        }
    }

    if (last_hb_wall_ < 0 || wall_ms - last_hb_wall_ >= prof_.heartbeat_ms) {
        HeartbeatMsg h;
        std::memset(&h, 0, sizeof h);
        h.sent_wall_ms = wall_ms;
        h.session = session_;
        seal(h.h, MT_HEARTBEAT, ++seq_, sizeof h);
        OutMsg o;
        std::memcpy(o.bytes.data(), &h, sizeof h);
        o.len = sizeof h;
        o.type = MT_HEARTBEAT;
        out.push_back(o);
        last_hb_wall_ = wall_ms;
    }
}

}  // namespace bg
