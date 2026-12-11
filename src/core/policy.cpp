#include "policy.h"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>

namespace bg {

namespace {

struct Field {
    const char* key;
    int32_t Policy::*member;
    int32_t lo, hi;
};

const Field kFields[] = {
    {"max_bolus_cu", &Policy::max_bolus_cu, 5, 3000},
    {"max_iob_cu", &Policy::max_iob_cu, 5, 6000},
    {"max_bolus_1h_cu", &Policy::max_bolus_1h_cu, 5, 6000},
    {"max_total_24h_cu", &Policy::max_total_24h_cu, 100, 30000},
    {"bolus_min_bg_mgdl", &Policy::bolus_min_bg_mgdl, 40, 150},
    {"projected_floor_mgdl", &Policy::projected_floor_mgdl, 40, 150},
    {"meal_min_bg_mgdl", &Policy::meal_min_bg_mgdl, 60, 200},
    {"max_uncounted_meal_cu", &Policy::max_uncounted_meal_cu, 5, 3000},
    {"uncounted_full_cap_bg_mgdl", &Policy::uncounted_full_cap_bg_mgdl, 80, 300},
    {"isf_mgdl_per_u", &Policy::isf_mgdl_per_u, 5, 400},
    {"icr_g_per_u", &Policy::icr_g_per_u, 2, 150},
    {"target_mgdl", &Policy::target_mgdl, 70, 200},
    {"calc_tol_cu", &Policy::calc_tol_cu, 0, 500},
    {"calc_tol_pct", &Policy::calc_tol_pct, 0, 100},
    {"iob_tol_cu", &Policy::iob_tol_cu, 0, 500},
    {"max_basal_cuh", &Policy::max_basal_cuh, 5, 1500},
    {"suspend_at_mgdl", &Policy::suspend_at_mgdl, 40, 120},
    {"predicted_suspend_mgdl", &Policy::predicted_suspend_mgdl, 40, 150},
    {"predict_horizon_min", &Policy::predict_horizon_min, 5, 60},
    {"resume_at_mgdl", &Policy::resume_at_mgdl, 50, 200},
    {"min_suspend_min", &Policy::min_suspend_min, 0, 240},
    {"max_suspend_min", &Policy::max_suspend_min, 15, 480},
    {"cgm_stale_min", &Policy::cgm_stale_min, 6, 120},
    {"bg_input_max_age_min", &Policy::bg_input_max_age_min, 1, 60},
    {"bg_match_tol_mgdl", &Policy::bg_match_tol_mgdl, 0, 100},
    {"dia_min", &Policy::dia_min, 120, 600},
    {"peak_min", &Policy::peak_min, 30, 240},
    {"carb_absorb_min", &Policy::carb_absorb_min, 60, 480},
    {"heartbeat_deadline_ms", &Policy::heartbeat_deadline_ms, 20, 60000},
    {"cmd_max_age_ms", &Policy::cmd_max_age_ms, 10, 60000},
    {"holdover_min", &Policy::holdover_min, 0, 240},
    {"crashloop_limit", &Policy::crashloop_limit, 1, 100},
    {"crashloop_window_ms", &Policy::crashloop_window_ms, 100, 3600000},
    {"malformed_limit", &Policy::malformed_limit, 1, 100},
    {"malformed_window_ms", &Policy::malformed_window_ms, 100, 3600000},
    {"runaway_tol_cu", &Policy::runaway_tol_cu, 1, 500},
    {"pump_keepalive_ms", &Policy::pump_keepalive_ms, 5, 5000},
};

PolicyLoad fail(int line, const std::string& msg) {
    PolicyLoad r;
    r.ok = false;
    r.error = (line > 0 ? "line " + std::to_string(line) + ": " : std::string()) + msg;
    return r;
}

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) --b;
    return s.substr(a, b - a);
}

// Strict integer: optional '-', digits only. No decimal point, no comma, no exponent. A profile
// that says "max_bolus_cu = 2,5" is an error, not 25 and not 2.
bool parse_int(const std::string& s, int64_t& out) {
    if (s.empty() || s.size() > 10) return false;
    size_t i = 0;
    bool neg = false;
    if (s[0] == '-') { neg = true; i = 1; }
    if (i >= s.size()) return false;
    int64_t v = 0;
    for (; i < s.size(); ++i) {
        if (s[i] < '0' || s[i] > '9') return false;
        v = v * 10 + (s[i] - '0');
    }
    out = neg ? -v : v;
    return true;
}

}  // namespace

PolicyLoad check_policy(const Policy& p) {
    for (const Field& f : kFields) {
        const int32_t v = p.*(f.member);
        if (v < f.lo || v > f.hi) return fail(0, std::string(f.key) + " out of range");
    }
    if (p.peak_min * 2 >= p.dia_min) return fail(0, "peak_min must be under half of dia_min");
    if (p.resume_at_mgdl < p.suspend_at_mgdl) return fail(0, "resume_at_mgdl below suspend_at_mgdl");
    if (p.min_suspend_min > p.max_suspend_min) return fail(0, "min_suspend_min above max_suspend_min");
    if (p.max_iob_cu < p.max_bolus_cu) return fail(0, "max_iob_cu below max_bolus_cu");
    PolicyLoad ok;
    ok.ok = true;
    return ok;
}

PolicyLoad load_policy_text(const std::string& text, Policy& out) {
    Policy p;  // start from defaults; the file overrides
    bool seen[sizeof kFields / sizeof kFields[0]] = {};
    std::istringstream in(text);
    std::string raw;
    int line = 0;
    while (std::getline(in, raw)) {
        ++line;
        const size_t hash = raw.find('#');
        std::string s = trim(hash == std::string::npos ? raw : raw.substr(0, hash));
        if (s.empty()) continue;
        const size_t eq = s.find('=');
        if (eq == std::string::npos) return fail(line, "expected key = value");
        const std::string key = trim(s.substr(0, eq));
        const std::string val = trim(s.substr(eq + 1));
        size_t idx = 0;
        for (; idx < sizeof kFields / sizeof kFields[0]; ++idx)
            if (key == kFields[idx].key) break;
        if (idx == sizeof kFields / sizeof kFields[0]) return fail(line, "unknown key '" + key + "'");
        if (seen[idx]) return fail(line, "duplicate key '" + key + "'");
        seen[idx] = true;
        int64_t v = 0;
        if (!parse_int(val, v)) return fail(line, "'" + val + "' is not a whole number");
        if (v < kFields[idx].lo || v > kFields[idx].hi)
            return fail(line, key + " = " + val + " outside " + std::to_string(kFields[idx].lo) + ".." +
                                  std::to_string(kFields[idx].hi));
        p.*(kFields[idx].member) = static_cast<int32_t>(v);
    }
    PolicyLoad c = check_policy(p);
    if (!c.ok) return c;
    out = p;
    return c;
}

PolicyLoad load_policy_file(const std::string& path, Policy& out) {
    std::ifstream f(path);
    if (!f) return fail(0, "cannot open " + path);
    std::stringstream ss;
    ss << f.rdbuf();
    return load_policy_text(ss.str(), out);
}

}  // namespace bg
