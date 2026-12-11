// One next action per rule, and the pump screen that shows it.
#include "next_step.h"

#include <cstdio>
#include <vector>

#include "supervisor.h"  // format_units

namespace bg {

const Rule kEveryRule[] = {
    Rule::Malformed,       Rule::NoSession,        Rule::DuplicateSeq,       Rule::Expired,
    Rule::DeliveryLocked,  Rule::LowSuspendActive, Rule::ControllerLost,     Rule::BolusInProgress,
    Rule::ControllerSuspended,
    Rule::MaxBolus,        Rule::GlucoseLow,       Rule::CgmStale,           Rule::BgInputStale,
    Rule::BgInputMismatch, Rule::IobCap,           Rule::HourlyCap,          Rule::DailyCap,
    Rule::ProjectedLow,    Rule::CalcDisagrees,    Rule::IobMismatch,        Rule::MealBelowThreshold,
    Rule::MealUncountedCap, Rule::PumpRefused,     Rule::CrashLoopBolus,
    Rule::MaxBasal,        Rule::ResumeRefused,
    Rule::ControllerSilent, Rule::ControllerDied,  Rule::CrashLoop,          Rule::HoldoverExpired,
    Rule::SensorLost,      Rule::MalformedBurst,   Rule::PumpRunaway,        Rule::PumpUnreachable,
    Rule::SupervisorRestarted, Rule::LowGlucose,   Rule::PredictedLow,       Rule::SuspendTooLong,
    Rule::PumpDeadman,
};
const size_t kEveryRuleCount = sizeof kEveryRule / sizeof kEveryRule[0];

namespace {

std::string units(int32_t cu) {
    char b[24];
    format_units(cu, b, sizeof b);
    return b;
}

std::string with_number(const char* fmt, long v) {
    char b[96];
    std::snprintf(b, sizeof b, fmt, v);
    return b;
}

std::string with_units(const char* fmt, int32_t cu) {
    char b[96];
    std::snprintf(b, sizeof b, fmt, units(cu).c_str());
    return b;
}

}  // namespace

std::string next_step(const AuditEvent& e) {
    const auto kind = static_cast<EventKind>(e.kind);
    if (kind == EventKind::Accept || kind == EventKind::Info || kind == EventKind::Clear) return {};
    switch (static_cast<Rule>(e.rule)) {
        case Rule::None: return {};
        // the message itself
        case Rule::Malformed: return "Enter the dose again; the request arrived damaged";
        case Rule::NoSession: return "Close and reopen the dose app, then enter the dose again";
        case Rule::DuplicateSeq: return "Nothing to do: the first copy was handled. See history";
        case Rule::Expired: return "Enter the dose again; this request arrived too late";
        // delivery state
        case Rule::DeliveryLocked: return "Check the pump and infusion site, then press Acknowledge";
        case Rule::LowSuspendActive: return "Treat the low first. A meal bolus needs its carbs entered";
        case Rule::ControllerLost: return "Wait for the dose app to restart, then try again";
        case Rule::BolusInProgress: return "Wait for the current bolus to finish";
        case Rule::ControllerSuspended: return "Resume insulin in the dose app first";
        // bolus limits
        case Rule::MaxBolus:
            return e.b > 0 ? with_units("Check the amount you typed; %s is the most per bolus", e.b)
                           : "Check the amount you typed";
        case Rule::GlucoseLow:
            return e.b > 0 ? with_number("Treat the low; no bolus at or below %ld mg/dL", e.b) : "Treat the low first";
        case Rule::CgmStale: return "Wait for a new sensor reading, then ask again";
        case Rule::BgInputStale: return "Recalculate with the current glucose reading";
        case Rule::BgInputMismatch: return "Recalculate; the glucose used is not the sensor's";
        case Rule::IobCap: return "Wait; too much insulin is still working";
        case Rule::HourlyCap: return "Wait; the hourly bolus limit is reached";
        case Rule::DailyCap: return "Call your care team; the 24-hour limit is reached";
        case Rule::ProjectedLow: return "Check the amount you typed; this dose would cause a low";
        case Rule::CalcDisagrees: return "Recalculate on the pump; dose and inputs disagree";
        case Rule::IobMismatch:
            return e.b > 0 ? with_units("Recalculate; %s of insulin is still on board", e.b)
                           : "Recalculate with insulin on board counted";
        case Rule::MealBelowThreshold: return "Enter the carbs to continue";
        case Rule::MealUncountedCap:
            return e.b > 0 ? with_units("Enter the carbs to continue, or take %s or less", e.b)
                           : "Enter the carbs to continue";
        case Rule::PumpRefused: return "Read the pump's alarm, then try again";
        case Rule::CrashLoopBolus: return "Check the dose app, then press Acknowledge";
        // basal
        case Rule::MaxBasal:
            return e.b > 0 ? with_units("Check the rate you typed; the old rate goes on (max %s/h)", e.b)
                           : "Check the rate you typed; the old rate goes on";
        case Rule::ResumeRefused: return "Wait; insulin restarts by itself when glucose recovers";
        // raised by bolusguard itself
        case Rule::ControllerSilent: return "Check the dose app; basal goes on for now";
        case Rule::ControllerDied: return "Reopen the dose app; basal goes on for now";
        case Rule::CrashLoop: return "Check the dose app, then press Acknowledge. Basal goes on";
        case Rule::HoldoverExpired: return "Restart the dose app, then press Acknowledge";
        case Rule::SensorLost: return "Check the sensor; calculated boluses wait for it";
        case Rule::MalformedBurst: return "Restart the dose app, then press Acknowledge";
        case Rule::PumpRunaway: return "Check glucose now; call your care team. Pump stopped";
        case Rule::PumpUnreachable: return "Check the pump is on and connected, then Acknowledge";
        case Rule::SupervisorRestarted: return "Nothing to do; check the history if a dose was due";
        case Rule::LowGlucose: return "Treat the low; insulin is paused";
        case Rule::PredictedLow: return "Keep fast sugar at hand; insulin is paused";
        case Rule::SuspendTooLong: return "Check glucose with a fingerstick; basal is back on";
        case Rule::PumpDeadman: return "Check the pump, then press Acknowledge";
    }
    return {};
}

namespace {

// Greedy word wrap to `cols`; words longer than a line are cut.
std::vector<std::string> wrap(const std::string& text, size_t cols) {
    std::vector<std::string> out;
    std::string line, word;
    auto flush_word = [&]() {
        if (word.empty()) return;
        if (!line.empty() && line.size() + 1 + word.size() > cols) { out.push_back(line); line.clear(); }
        while (word.size() > cols) { out.push_back(word.substr(0, cols)); word.erase(0, cols); }
        line += line.empty() ? word : " " + word;
        word.clear();
    };
    for (char ch : text) {
        if (ch == ' ') flush_word();
        else word += ch;
    }
    flush_word();
    if (!line.empty()) out.push_back(line);
    return out;
}

std::string row(const std::string& s) {
    std::string r = "| " + s;
    r.resize(kPumpScreenCols + 2, ' ');
    return r + " |\n";
}

}  // namespace

std::string pump_screen(const AuditEvent& e, int minute) {
    const auto kind = static_cast<EventKind>(e.kind);
    const bool alarm = kind == EventKind::Alarm;
    const std::string edge = "+" + std::string(kPumpScreenCols + 2, '-') + "+\n";
    std::string s = edge;

    char top[64];
    if (e.c >= 0)
        std::snprintf(top, sizeof top, "%-10s min %-5d %4d mg/dL", alarm ? "ALARM" : "REFUSED", minute, static_cast<int>(e.c));
    else
        std::snprintf(top, sizeof top, "%-10s min %-5d", alarm ? "ALARM" : "REFUSED", minute);
    s += row(top);
    s += row("");
    std::string why = e.text;  // the top row already says REFUSED
    if (why.rfind("Refused ", 0) == 0) why.erase(0, 8);
    for (const std::string& l : wrap(why, kPumpScreenCols)) s += row(l);
    const std::string next = next_step(e);
    if (!next.empty()) {
        s += row("");
        const std::vector<std::string> lines = wrap(next, kPumpScreenCols - 7);
        for (size_t i = 0; i < lines.size(); ++i) s += row((i == 0 ? "NEXT > " : "       ") + lines[i]);
    }
    return s + edge;
}

ScreenTally pump_screens(const RunRecord& r, std::string* out) {
    ScreenTally t;
    for (const AuditEvent& e : r.events) {
        const auto k = static_cast<EventKind>(e.kind);
        const bool refusal = k == EventKind::Veto || k == EventKind::Reject;
        if (!refusal && k != EventKind::Alarm) continue;
        const bool has_next = !next_step(e).empty();
        (refusal ? t.refusals : t.alarms) += 1;
        (refusal ? t.refusals_with_next : t.alarms_with_next) += has_next;
        if (out) *out += pump_screen(e, static_cast<int>((e.therapy_ms - r.window_start_ms) / 60000));
    }
    return t;
}

}  // namespace bg
