#include "scenario.h"
#include "wire.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace bg {

namespace {

bool to_i32(const std::string& s, int32_t& v) {
    if (s.empty() || s.size() > 9) return false;
    size_t i = 0;
    bool neg = false;
    if (s[0] == '-') { neg = true; i = 1; }
    if (i == s.size()) return false;
    int32_t x = 0;
    for (; i < s.size(); ++i) {
        if (s[i] < '0' || s[i] > '9') return false;
        x = x * 10 + (s[i] - '0');
    }
    v = neg ? -x : x;
    return true;
}

std::vector<std::string> words(const std::string& s) {
    std::vector<std::string> w;
    std::istringstream in(s);
    std::string x;
    while (in >> x) w.push_back(x);
    return w;
}

std::string rest_after(const std::string& line, const std::string& key) {
    size_t p = line.find(key);
    if (p == std::string::npos) return "";
    p += key.size();
    while (p < line.size() && (line[p] == ' ' || line[p] == '\t')) ++p;
    return line.substr(p);
}

}  // namespace

Rule rule_from_name(const std::string& s) {
    for (int i = 0; i <= 80; ++i) {
        const Rule r = static_cast<Rule>(i);
        const char* n = rule_name(r);
        if (s == n && std::string(n) != "UNKNOWN") return r;
    }
    return Rule::None;
}

bool mode_from_name(const std::string& s, Mode& m) {
    if (s == "RUNNING") { m = Mode::Running; return true; }
    if (s == "LOW_SUSPEND") { m = Mode::LowSuspend; return true; }
    if (s == "HOLDOVER") { m = Mode::Holdover; return true; }
    if (s == "STOPPED") { m = Mode::Stopped; return true; }
    if (s == "STARTING") { m = Mode::Starting; return true; }
    return false;
}

bool load_scenario(const std::string& path, Scenario& out, std::string& err) {
    std::ifstream f(path);
    if (!f) { err = "cannot open " + path; return false; }
    Scenario s;
    s.file = path;
    std::string raw;
    int ln = 0;
    auto bad = [&](const std::string& why) {
        err = path + ":" + std::to_string(ln) + ": " + why;
        return false;
    };
    while (std::getline(f, raw)) {
        ++ln;
        std::string line = raw;
        const size_t hash = line.find(" #");
        if (!line.empty() && line[0] == '#') continue;
        if (hash != std::string::npos) line = line.substr(0, hash);
        std::vector<std::string> w = words(line);
        if (w.empty()) continue;
        const std::string& k = w[0];
        if (k == "name" && w.size() >= 2) s.name = w[1];
        else if (k == "title") s.title = rest_after(line, "title");
        else if (k == "recall") s.recall = rest_after(line, "recall");
        else if (k == "recording" && w.size() == 2) s.recording = w[1];
        else if (k == "start" && w.size() == 2) { if (!to_i32(w[1], s.start_min)) return bad("start"); }
        else if (k == "length" && w.size() == 2) { if (!to_i32(w[1], s.length_min) || s.length_min <= 0) return bad("length"); }
        else if (k == "speed" && w.size() == 2) { if (!to_i32(w[1], s.speed) || s.speed < 1) return bad("speed"); }
        else if (k == "replay" && w.size() == 2) {
            if (w[1] == "on") s.replay_doses = true;
            else if (w[1] == "off") s.replay_doses = false;
            else return bad("replay on|off");
        } else if (k == "parser" && w.size() == 2) {
            if (w[1] == "correct") s.parser = ParserMode::Correct;
            else if (w[1] == "drop_leading_decimal") s.parser = ParserMode::DropLeadingDecimal;
            else if (w[1] == "ignore_comma") s.parser = ParserMode::IgnoreComma;
            else if (w[1] == "duplicate_digit") s.parser = ParserMode::DuplicateDigit;
            else return bad("unknown parser");
        } else if (k == "locale" && w.size() == 2 && (w[1] == "." || w[1] == ",")) s.locale_decimal = w[1][0];
        else if (k == "calc_fault" && w.size() == 2) {
            if (w[1] == "stale_bg") s.calc_fault = CalcFault::StaleBg;
            else if (w[1] == "ignore_iob") s.calc_fault = CalcFault::IgnoreIob;
            else return bad("unknown calc_fault");
        } else if (k == "harness" && w.size() >= 2) {
            s.in_sim = std::find(w.begin(), w.end(), "sim") != w.end();
            s.in_e2e = std::find(w.begin(), w.end(), "e2e") != w.end();
        } else if (k == "policy" && w.size() >= 2) {
            s.policy_overrides += rest_after(line, "policy") + "\n";
        } else if (k == "at" && w.size() >= 3) {
            Action a;
            if (!to_i32(w[1], a.minute) || a.minute < 0) return bad("at <minute>");
            const std::string& v = w[2];
            auto need = [&](size_t n) { return w.size() >= n; };
            if (v == "type_bolus" && need(4)) {
                a.kind = ActKind::TypeBolus;
                a.text = w[3];
                if (w.size() >= 5 && w[4] == "correction") a.carbs = 0;
                else if (w.size() >= 6 && w[4] == "meal") { if (!to_i32(w[5], a.carbs)) return bad("meal grams"); }
                else if (w.size() == 5 && w[4] == "meal") a.carbs = kCarbsUncountedMeal;
                else a.carbs = -1;
            } else if (v == "type_basal" && need(4)) { a.kind = ActKind::TypeBasal; a.text = w[3]; }
            else if (v == "bolus" && need(4)) { a.kind = ActKind::Bolus; if (!to_i32(w[3], a.value)) return bad("bolus cU"); }
            else if (v == "calc_bolus" && need(4)) { a.kind = ActKind::CalcBolus; if (!to_i32(w[3], a.value)) return bad("carbs"); }
            else if (v == "suspend") a.kind = ActKind::Suspend;
            else if (v == "resume") a.kind = ActKind::Resume;
            else if (v == "retransmit") a.kind = ActKind::Retransmit;
            else if (v == "corrupt" && need(4)) { a.kind = ActKind::Corrupt; if (!to_i32(w[3], a.value)) return bad("count"); }
            else if (v == "hang") a.kind = ActKind::Hang;
            else if (v == "crash") a.kind = ActKind::Crash;
            else if (v == "crash_loop" && need(4)) { a.kind = ActKind::CrashLoop; if (!to_i32(w[3], a.value)) return bad("count"); }
            else if (v == "kill_pump") {  // optional: restart after n ms (wall), as slm would
                a.kind = ActKind::KillPump;
                if (w.size() >= 4 && !to_i32(w[3], a.value)) return bad("ms");
            }
            else if (v == "pump_reservoir" && need(4)) { a.kind = ActKind::PumpReservoir; if (!to_i32(w[3], a.value)) return bad("cU"); }
            else if (v == "pump_overdeliver" && need(4)) { a.kind = ActKind::PumpOverdeliver; if (!to_i32(w[3], a.value)) return bad("pct"); }
            else if (v == "sensor_stop") a.kind = ActKind::SensorStop;
            else if (v == "sensor_start") a.kind = ActKind::SensorStart;
            else if (v == "kill_guard" && need(4)) { a.kind = ActKind::KillGuard; if (!to_i32(w[3], a.value)) return bad("ms"); }
            else if (v == "ack") a.kind = ActKind::Ack;
            else if (v == "direct_pump_write") a.kind = ActKind::DirectPumpWrite;
            else if (v == "stack" && w.size() >= 6) {
                // stack <count> <every_min> <cU>
                int32_t n = 0, every = 0, cu = 0;
                if (!to_i32(w[3], n) || !to_i32(w[4], every) || !to_i32(w[5], cu) || n <= 0 || every <= 0) return bad("stack");
                for (int i = 0; i < n; ++i) {
                    Action b;
                    b.minute = a.minute + i * every;
                    b.kind = ActKind::Bolus;
                    b.value = cu;
                    s.actions.push_back(b);
                }
                continue;
            } else return bad("unknown action '" + v + "'");
            s.actions.push_back(a);
        } else if (k == "expect" && w.size() >= 2) {
            Expect e;
            e.line = line;
            const std::string& v = w[1];
            auto at = [&](size_t i) {
                if (w.size() > i + 1 && w[i] == "at") return to_i32(w[i + 1], e.minute);
                return w.size() <= i;
            };
            if (v == "veto" && w.size() >= 3) {
                e.kind = ExpKind::Veto;
                e.rule = rule_from_name(w[2]);
                if (e.rule == Rule::None) return bad("unknown rule " + w[2]);
                if (!at(3)) return bad("expect veto RULE [at M]");
            } else if (v == "no_veto") e.kind = ExpKind::NoVeto;
            else if (v == "max_vetoes" && w.size() == 3) { e.kind = ExpKind::MaxVetoes; if (!to_i32(w[2], e.value)) return bad("n"); }
            else if ((v == "alarm" || v == "no_alarm") && w.size() >= 3) {
                e.kind = v == "alarm" ? ExpKind::Alarm : ExpKind::NoAlarm;
                e.rule = rule_from_name(w[2]);
                if (e.rule == Rule::None) return bad("unknown rule " + w[2]);
                if (!at(3)) return bad("expect alarm RULE [at M]");
            } else if (v == "no_alarms") e.kind = ExpKind::NoAlarms;
            else if ((v == "mode" || v == "final_mode") && w.size() == 3) {
                e.kind = v == "mode" ? ExpKind::ModeSeen : ExpKind::FinalMode;
                if (!mode_from_name(w[2], e.mode)) return bad("unknown mode " + w[2]);
            } else if (v == "max_bolus_delivered" && w.size() == 3) {
                e.kind = ExpKind::MaxBolusDelivered;
                if (!to_i32(w[2], e.value)) return bad("cU");
            } else if (v == "basal_at" && w.size() == 4) {
                e.kind = ExpKind::BasalAt;
                if (!to_i32(w[2], e.minute)) return bad("minute");
                if (w[3] == "on") e.value = 1;
                else if (w[3] == "off") e.value = 0;
                else return bad("on|off");
            } else if (v == "overdelivery_le" && w.size() == 3) {
                e.kind = ExpKind::OverdeliveryLe;
                if (!to_i32(w[2], e.value)) return bad("cU");
            } else if (v == "accepts_ge" && w.size() == 3) {
                e.kind = ExpKind::AcceptsGe;
                if (!to_i32(w[2], e.value)) return bad("n");
            } else if (v == "accepted" && w.size() >= 3) {
                e.kind = ExpKind::Accepted;
                if (!to_i32(w[2], e.value)) return bad("cU");
                if (!at(3)) return bad("expect accepted CU [at M]");
            } else if (v == "boluses_delivered" && w.size() == 3) {
                e.kind = ExpKind::BolusesDelivered;
                if (!to_i32(w[2], e.value)) return bad("n");
            } else if (v == "pump_write_denied") e.kind = ExpKind::PumpWriteDenied;
            else return bad("unknown expectation '" + v + "'");
            s.expects.push_back(e);
        } else {
            return bad("cannot read '" + raw + "'");
        }
    }
    if (s.name.empty() || s.recording.empty()) { err = path + ": needs name and recording"; return false; }
    if (s.expects.empty()) { err = path + ": a scenario without expectations proves nothing"; return false; }
    std::stable_sort(s.actions.begin(), s.actions.end(), [](const Action& a, const Action& b) { return a.minute < b.minute; });
    out = std::move(s);
    return true;
}

// ---------------------------------------------------------------------------------------------

int32_t parse_dose_text(const std::string& in, ParserMode mode, char locale_decimal) {
    std::string t = in;
    char sep = locale_decimal;
    switch (mode) {
        case ParserMode::Correct: break;
        case ParserMode::DropLeadingDecimal:
            // Defect re-created from FDA recall Z-0591-2024: a decimal point typed as the first
            // character is not recorded, so ".3" becomes "3".
            if (!t.empty() && t[0] == sep) t.erase(0, 1);
            break;
        case ParserMode::IgnoreComma: {
            // Defect re-created from FDA recall Z-2016-2025: a comma decimal separator is not
            // recognised and silently dropped, so "0,1" becomes 1 unit.
            std::string u;
            for (char ch : t)
                if (ch != ',') u += ch;
            t = u;
            sep = '.';
            break;
        }
        case ParserMode::DuplicateDigit:
            // Defect re-created from FDA recall Z-0132-2026: a single typed digit is entered
            // twice, so "2" becomes "22".
            if (t.size() == 1 && t[0] >= '0' && t[0] <= '9') t += t[0];
            break;
    }
    // A careful parser: digits, at most one separator, at most two decimals. Anything else is
    // refused so the user is asked again; nothing is guessed.
    if (t.empty() || t.size() > 8) return -1;
    int64_t whole = 0, frac = 0;
    int fd = 0;
    bool seen_sep = false, any_digit = false;
    for (char ch : t) {
        if (ch == sep) {
            if (seen_sep) return -1;
            seen_sep = true;
        } else if (ch >= '0' && ch <= '9') {
            any_digit = true;
            if (seen_sep) {
                if (++fd > 2) return -1;
                frac = frac * 10 + (ch - '0');
            } else {
                whole = whole * 10 + (ch - '0');
            }
        } else {
            return -1;
        }
    }
    if (!any_digit) return -1;
    if (fd == 1) frac *= 10;
    const int64_t cu = whole * 100 + frac;
    return cu > 100000 ? -1 : static_cast<int32_t>(cu);
}

// ---------------------------------------------------------------------------------------------

Judgement judge(const Scenario& s, const RunRecord& r, int32_t tol) {
    Judgement j;
    auto minute_of = [&](const AuditEvent& e) {
        return static_cast<int32_t>((e.therapy_ms - r.window_start_ms) / 60000);
    };
    auto near = [&](int32_t m, int32_t want) { return want < 0 || (m >= want - 1 && m <= want + tol); };
    for (const Expect& e : s.expects) {
        bool ok = false;
        std::string detail;
        switch (e.kind) {
            case ExpKind::Veto:
                for (const AuditEvent& ev : r.events)
                    if ((ev.kind == static_cast<uint16_t>(EventKind::Veto) || ev.kind == static_cast<uint16_t>(EventKind::Reject)) &&
                        ev.rule == static_cast<uint16_t>(e.rule) && near(minute_of(ev), e.minute)) {
                        ok = true;
                        detail = ev.text;
                        break;
                    }
                break;
            case ExpKind::NoVeto:
            case ExpKind::MaxVetoes: {
                int n = 0;
                for (const AuditEvent& ev : r.events)
                    if (ev.kind == static_cast<uint16_t>(EventKind::Veto) || ev.kind == static_cast<uint16_t>(EventKind::Reject)) {
                        if (detail.empty()) detail = ev.text;
                        ++n;
                    }
                ok = e.kind == ExpKind::NoVeto ? n == 0 : n <= e.value;
                detail = std::to_string(n) + " vetoes" + (detail.empty() ? "" : "; first: " + detail);
                break;
            }
            case ExpKind::Alarm:
            case ExpKind::NoAlarm: {
                bool seen = false;
                for (const AuditEvent& ev : r.events)
                    if (ev.kind == static_cast<uint16_t>(EventKind::Alarm) && ev.rule == static_cast<uint16_t>(e.rule) &&
                        near(minute_of(ev), e.minute)) {
                        seen = true;
                        detail = ev.text;
                        break;
                    }
                ok = e.kind == ExpKind::Alarm ? seen : !seen;
                break;
            }
            case ExpKind::NoAlarms: {
                int n = 0;
                for (const AuditEvent& ev : r.events)
                    if (ev.kind == static_cast<uint16_t>(EventKind::Alarm)) {
                        if (!n) detail = ev.text;
                        ++n;
                    }
                ok = n == 0;
                break;
            }
            case ExpKind::ModeSeen:
                ok = std::find(r.modes_seen.begin(), r.modes_seen.end(), e.mode) != r.modes_seen.end();
                break;
            case ExpKind::FinalMode:
                ok = r.final_mode == e.mode;
                detail = std::string("final ") + mode_name(r.final_mode);
                break;
            case ExpKind::MaxBolusDelivered: {
                int32_t mx = 0;
                for (int32_t b : r.bolus_sizes_cu) mx = std::max(mx, b);
                ok = mx <= e.value;
                detail = "largest " + std::to_string(mx) + " cU";
                break;
            }
            case ExpKind::BasalAt: {
                const PumpSample* best = nullptr;
                for (const PumpSample& p : r.pump)
                    if (p.minute <= e.minute) best = &p;
                if (best) {
                    const bool on = best->running && best->basal_cuh > 0;
                    ok = on == (e.value == 1);
                    detail = "basal " + std::to_string(best->basal_cuh) + " cU/h at minute " + std::to_string(best->minute);
                } else {
                    detail = "no pump sample";
                }
                break;
            }
            case ExpKind::OverdeliveryLe:
                ok = r.final_overdelivery_cu <= e.value;
                detail = std::to_string(r.final_overdelivery_cu) + " cU over";
                break;
            case ExpKind::AcceptsGe: {
                int n = 0;
                for (const AuditEvent& ev : r.events)
                    if (ev.kind == static_cast<uint16_t>(EventKind::Accept)) ++n;
                ok = n >= e.value;
                detail = std::to_string(n) + " accepted";
                break;
            }
            case ExpKind::Accepted:
                for (const AuditEvent& ev : r.events)
                    if (ev.kind == static_cast<uint16_t>(EventKind::Accept) && ev.cmd_kind == 1 && ev.a == e.value &&
                        near(minute_of(ev), e.minute)) {
                        ok = true;
                        detail = ev.text;
                        break;
                    }
                break;
            case ExpKind::BolusesDelivered: {
                int n = 0;
                for (int32_t b : r.bolus_sizes_cu) n += b > 0;
                ok = n == e.value;
                detail = std::to_string(n) + " delivered";
                break;
            }
            case ExpKind::PumpWriteDenied:
                ok = r.pump_write_attempts > 0 && r.pump_write_denied == r.pump_write_attempts;
                detail = std::to_string(r.pump_write_denied) + "/" + std::to_string(r.pump_write_attempts) + " denied";
                break;
        }
        if (!ok) j.pass = false;
        j.lines.push_back(std::string(ok ? "ok   " : "FAIL ") + e.line + (detail.empty() ? "" : "  -> " + detail));
    }
    return j;
}

}  // namespace bg
