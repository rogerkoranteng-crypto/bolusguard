// Recall board: wrong commands from the scenario file, verdicts from the run.
#include "recall_board.h"

#include <algorithm>
#include <cstdio>

#include "supervisor.h"  // format_units
#include "wire.h"

namespace bg {

namespace {

std::string units(int32_t cu, bool per_hour) {
    char b[32];
    format_units(cu, b, sizeof b);
    return per_hour ? std::string(b) + "/h" : std::string(b);
}

bool is_digit(char ch) { return ch >= '0' && ch <= '9'; }

int32_t minute_of(const AuditEvent& e, const RunRecord& r) {
    return static_cast<int32_t>((e.therapy_ms - r.window_start_ms) / 60000);
}

bool bolus_accepted_before(const RunRecord& r, int32_t minute) {
    for (const AuditEvent& e : r.events)
        if (e.kind == static_cast<uint16_t>(EventKind::Accept) && e.cmd_kind == static_cast<uint16_t>(CmdKind::Bolus) &&
            minute_of(e, r) < minute)
            return true;
    return false;
}

}  // namespace

std::string recall_number(const std::string& s) {
    for (size_t i = 0; i + 9 <= s.size(); ++i) {
        if (s[i] != 'Z' || s[i + 1] != '-') continue;
        size_t j = i + 2, d = 0;
        while (j < s.size() && is_digit(s[j]) && d < 4) { ++j; ++d; }
        if (d != 4 || j >= s.size() || s[j] != '-') continue;
        size_t k = j + 1, e = 0;
        while (k < s.size() && is_digit(s[k]) && e < 4) { ++k; ++e; }
        if (e >= 2) return s.substr(i, k - i);
    }
    return {};
}

std::vector<WrongCommand> wrong_commands(const Scenario& sc, const RunRecord& r) {
    std::vector<Action> acts = sc.actions;
    std::stable_sort(acts.begin(), acts.end(), [](const Action& a, const Action& b) { return a.minute < b.minute; });
    std::vector<WrongCommand> out;
    bool sensor_on = true;
    uint16_t last_kind = 0;
    int32_t last_amount = 0;
    for (const Action& a : acts) {
        WrongCommand w;
        w.minute = a.minute;
        switch (a.kind) {
            case ActKind::TypeBolus:
            case ActKind::TypeBasal: {
                const bool basal = a.kind == ActKind::TypeBasal;
                w.cmd_kind = static_cast<uint16_t>(basal ? CmdKind::SetBasal : CmdKind::Bolus);
                w.sent = parse_dose_text(a.text, sc.parser, sc.locale_decimal);
                w.meant = parse_dose_text(a.text, ParserMode::Correct, sc.locale_decimal);
                if (w.sent >= 0) { last_kind = w.cmd_kind; last_amount = w.sent; }
                if (w.sent <= 0 || w.sent == w.meant) break;
                w.how = "\"" + a.text + "\" sent as " + units(w.sent, basal);
                out.push_back(w);
                break;
            }
            case ActKind::Bolus:
                last_kind = static_cast<uint16_t>(CmdKind::Bolus);
                last_amount = a.value;
                break;
            case ActKind::CalcBolus:
                // The calculated amount is the controller's business; what makes it wrong is the input
                // the recalled calculator used. The verdict match below goes by minute, not amount.
                w.cmd_kind = static_cast<uint16_t>(CmdKind::Bolus);
                w.sent = -1;
                if (sc.calc_fault == CalcFault::StaleBg) w.how = "calculated from glucose 45 min old";
                else if (sc.calc_fault == CalcFault::IgnoreIob && bolus_accepted_before(r, a.minute))
                    w.how = "calculated with insulin on board left out";
                else if (!sensor_on) w.how = "calculated with no current sensor glucose";
                if (!w.how.empty()) out.push_back(w);
                last_kind = w.cmd_kind;
                last_amount = -1;
                break;
            case ActKind::Retransmit:
                if (!last_kind) break;
                w.cmd_kind = last_kind;
                w.sent = last_amount;
                w.retransmit = true;
                w.how = "the same command sent again";
                out.push_back(w);
                break;
            case ActKind::SensorStop: sensor_on = false; break;
            case ActKind::SensorStart: sensor_on = true; break;
            default: break;
        }
    }
    return out;
}

BoardRow score_recall(const Scenario& sc, const RunRecord& r, int32_t tol) {
    BoardRow row;
    row.recall = recall_number(sc.recall);
    row.same_class = !row.recall.empty() && sc.recall.rfind("FDA ", 0) != 0;
    bool crash_loop = false, motor = false, link = false;
    int32_t crash_min = -1;
    for (const Action& a : sc.actions) {
        if (a.kind == ActKind::CrashLoop) { crash_loop = true; crash_min = a.minute; }
        if (a.kind == ActKind::PumpOverdeliver) motor = true;
        if (a.kind == ActKind::Retransmit) link = true;
    }
    if (!row.recall.empty()) row.clause = motor ? "(b)(1)(ii)" : (crash_loop || link) ? "(b)(4)" : "(b)(3)(iv)";

    std::vector<bool> used(r.events.size(), false);
    for (const WrongCommand& w : wrong_commands(sc, r)) {
        ++row.wrong;
        const bool basal = w.cmd_kind == static_cast<uint16_t>(CmdKind::SetBasal);
        const std::string amount = w.sent > 0 ? units(w.sent, basal) + " " : std::string();
        int hit = -1;
        for (size_t i = 0; i < r.events.size() && hit < 0; ++i) {
            const AuditEvent& e = r.events[i];
            const int32_t m = minute_of(e, r);
            if (used[i] || m < w.minute - (w.retransmit ? 0 : 1) || m > w.minute + tol) continue;
            const auto k = static_cast<EventKind>(e.kind);
            if (k == EventKind::Reject && (w.retransmit || e.rule != static_cast<uint16_t>(Rule::DuplicateSeq))) hit = static_cast<int>(i);
            else if ((k == EventKind::Veto || k == EventKind::Accept) && e.cmd_kind == w.cmd_kind &&
                     (w.sent < 0 || e.a == w.sent))
                hit = static_cast<int>(i);
        }
        if (hit < 0) { row.verdicts.push_back(amount + "no verdict found"); continue; }
        used[static_cast<size_t>(hit)] = true;
        const AuditEvent& e = r.events[static_cast<size_t>(hit)];
        const std::string shown = amount.empty() ? units(e.a, basal) + " " : amount;
        if (e.kind == static_cast<uint16_t>(EventKind::Accept)) {
            ++row.through;
            row.verdicts.push_back(shown + "let through at " + std::to_string(e.c) + " mg/dL");
        } else {
            ++row.refused;
            row.verdicts.push_back((w.retransmit ? std::string("repeat ") : shown) + rule_name(static_cast<Rule>(e.rule)));
        }
    }

    if (crash_loop) {
        int on = 0, total = 0, held = 0;
        for (const PumpSample& p : r.pump)
            if (p.minute > crash_min) { ++total; on += p.running && p.basal_cuh > 0; }
        for (const AuditEvent& e : r.events)
            if (e.kind == static_cast<uint16_t>(EventKind::Veto) && e.rule == static_cast<uint16_t>(Rule::CrashLoopBolus)) ++held;
        bool alarm = false;
        for (const AuditEvent& e : r.events)
            alarm |= e.kind == static_cast<uint16_t>(EventKind::Alarm) && e.rule == static_cast<uint16_t>(Rule::CrashLoop);
        row.delivery = std::string(alarm ? "CRASH_LOOP alarm; " : "no crash-loop alarm; ") + "basal on " +
                       std::to_string(on) + " of " + std::to_string(total) + " sampled minutes; " + std::to_string(held) +
                       " bolus held for a person";
    }
    if (motor) {
        row.delivery = std::string("pump ") + (r.final_mode == Mode::Stopped ? "STOPPED" : mode_name(r.final_mode)) + ", " +
                       units(static_cast<int32_t>(r.final_overdelivery_cu), false) + " over what was authorised";
    }
    return row;
}

std::string board_line(const Scenario& sc, const BoardRow& row) {
    char head[160];
    std::snprintf(head, sizeof head, "board %-12s %-26s wrong %d refused %d through %d  %s%s", row.recall.empty() ? "-" : row.recall.c_str(),
                  sc.name.c_str(), row.wrong, row.refused, row.through, row.clause.empty() ? "-" : row.clause.c_str(), row.same_class ? "  same-class" : "");
    std::string s = head;
    s += " |";
    for (size_t i = 0; i < row.verdicts.size(); ++i) s += (i ? "; " : " ") + row.verdicts[i];
    if (!row.delivery.empty()) s += (row.verdicts.empty() ? " " : "; ") + row.delivery;
    return s;
}

}  // namespace bg
