// bg-sim: run scenarios in the in-process simulator.
//
//   bg-sim --data DIR --check scenarios/S01.scn     judge one scenario (exit 1 on failure)
//          [--screen]                               ... and show every refusal and alarm as the pump screen
//          [--board]                                ... and print the recall-board row (src/core/recall_board.h)
//   bg-sim --data DIR --sweep [--json FILE]         replay every recording end to end, count vetoes
//   bg-sim --data DIR --trace S.scn --out T.csv     per-minute trace + audit log for plots
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <map>
#include <string>
#include <vector>

#include "next_step.h"
#include "recall_board.h"
#include "sim.h"

using namespace bg;

namespace {

std::string g_data = "data";
bool g_screen = false;
bool g_board = false;   // --board: the recall-board row for this run  // --screen: print each refusal and alarm as the pump screen shows it

bool prepare(const Scenario& sc, Recording& rec, Policy& pol) {
    std::string err;
    if (!load_recording(g_data + "/replay/" + sc.recording + ".csv", rec, err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return false;
    }
    if (!policy_for(g_data + "/profiles/" + sc.recording + ".prof", sc, pol, err)) {
        std::fprintf(stderr, "policy: %s\n", err.c_str());
        return false;
    }
    return true;
}

SimOptions options_for(const Policy& pol, const Scenario& sc) {
    SimOptions o;
    o.speed = sc.speed;
    o.controller.isf_mgdl_per_u = pol.isf_mgdl_per_u;
    o.controller.icr_g_per_u = pol.icr_g_per_u;
    o.controller.target_mgdl = pol.target_mgdl;
    o.controller.dia_min = pol.dia_min;
    o.controller.peak_min = pol.peak_min;
    return o;
}

int check(const std::string& path) {
    Scenario sc;
    std::string err;
    if (!load_scenario(path, sc, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 2; }
    if (!sc.in_sim) { std::printf("%s: e2e only\n", sc.name.c_str()); return 0; }
    Recording rec;
    Policy pol;
    if (!prepare(sc, rec, pol)) return 2;
    const SimResult r = run_sim(sc, rec, pol, options_for(pol, sc));
    std::printf("%s  %s\n", sc.name.c_str(), sc.title.c_str());
    for (const std::string& l : r.judgement.lines) std::printf("  %s\n", l.c_str());
    std::printf("  %zu audit events, %d commands, final mode %s -> %s\n", r.record.events.size(), r.commands_sent,
                mode_name(r.record.final_mode), r.judgement.pass ? "PASS" : "FAIL");
    if (g_screen) {
        std::string screens;
        const ScreenTally t = pump_screens(r.record, &screens);
        std::fputs(screens.c_str(), stdout);
        std::printf("  pump screen: refusals %d, with a next step %d; alarms %d, with a next step %d\n", t.refusals,
                    t.refusals_with_next, t.alarms, t.alarms_with_next);
    }
    if (g_board) std::printf("%s\n", board_line(sc, score_recall(sc, r.record, 5)).c_str());
    if (!r.judgement.pass) {
        for (const AuditEvent& e : r.record.events)
            std::printf("    %6.1f min  %-8s %-20s %s\n", (e.therapy_ms - r.record.window_start_ms) / 60000.0,
                        event_kind_name(static_cast<EventKind>(e.kind)), rule_name(static_cast<Rule>(e.rule)), e.text);
    }
    return r.judgement.pass ? 0 : 1;
}

int trace(const std::string& path, const std::string& out) {
    Scenario sc;
    std::string err;
    if (!load_scenario(path, sc, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 2; }
    Recording rec;
    Policy pol;
    if (!prepare(sc, rec, pol)) return 2;
    const SimResult r = run_sim(sc, rec, pol, options_for(pol, sc));
    FILE* f = std::fopen(out.c_str(), "w");
    if (!f) return 2;
    std::fprintf(f, "minute,cgm_mgdl,iob_cu,basal_cuh,delivered_mu,mode\n");
    for (const TracePoint& t : r.trace)
        std::fprintf(f, "%d,%d,%d,%d,%lld,%d\n", t.minute, t.cgm_mgdl, t.iob_cu, t.basal_cuh,
                     static_cast<long long>(t.delivered_mu), t.mode);
    std::fclose(f);
    const std::string ev = out + ".events";
    f = std::fopen(ev.c_str(), "w");
    if (!f) return 2;
    for (const AuditEvent& e : r.record.events)
        std::fprintf(f, "%.2f\t%s\t%s\t%d\t%d\t%d\t%s\n", (e.therapy_ms - r.record.window_start_ms) / 60000.0,
                     event_kind_name(static_cast<EventKind>(e.kind)), rule_name(static_cast<Rule>(e.rule)), e.a, e.b, e.c,
                     e.text);
    std::fclose(f);
    return 0;
}

std::vector<std::string> recordings() {
    std::vector<std::string> v;
    DIR* d = opendir((g_data + "/replay").c_str());
    if (!d) return v;
    while (dirent* e = readdir(d)) {
        std::string n = e->d_name;
        if (n.size() > 4 && n.substr(n.size() - 4) == ".csv") v.push_back(n.substr(0, n.size() - 4));
    }
    closedir(d);
    std::sort(v.begin(), v.end());
    return v;
}

// Replay every recording in full with a healthy controller: every veto here is a veto of a dose
// a ward actually gave. Reported, not hidden.
int sweep(const std::string& json_out) {
    struct Row { std::string rec; int boluses = 0, accepted = 0, vetoed = 0, basal = 0, basal_vetoed = 0, suspends = 0;
                 int minutes_suspended = 0, minutes_total = 0, minutes_suspended_low = 0, suspend_limit_hits = 0;
                 std::map<std::string, int> by_rule; };
    std::vector<Row> rows;
    int total_b = 0, total_v = 0, total_basal = 0, total_bv = 0, unexplained = 0;
    long tot_min = 0, tot_susp = 0, tot_susp_low = 0;
    std::map<std::string, int> all_rules;
    for (const std::string& name : recordings()) {
        Scenario sc;
        sc.name = "sweep-" + name;
        sc.recording = name;
        sc.start_min = 0;
        Recording rec;
        Policy pol;
        if (!prepare(sc, rec, pol)) return 2;
        sc.length_min = rec.rows.back().minute;
        SimOptions o = options_for(pol, sc);
        o.speed = 600;
        o.step_wall_ms = 50;
        o.controller.heartbeat_ms = 250;
        o.pump.reservoir_mu = 10000000;  // reservoir changes are not in the record
        const SimResult r = run_sim(sc, rec, pol, o);
        Row row;
        row.rec = name;
        for (const ReplayRow& rr : rec.rows) row.boluses += rr.bolus_cu > 0;
        for (const AuditEvent& e : r.record.events) {
            const EventKind k = static_cast<EventKind>(e.kind);
            const bool is_bolus = e.cmd_kind == static_cast<uint16_t>(CmdKind::Bolus);
            if (k == EventKind::Accept && is_bolus && e.a > 0) ++row.accepted;
            if ((k == EventKind::Veto || k == EventKind::Reject)) {
                const std::string rn = rule_name(static_cast<Rule>(e.rule));
                if (!is_bolus) ++row.basal_vetoed;
                else ++row.vetoed;
                // On real ward data the acceptable reasons to refuse a recorded bolus are glucose-based
                // (low now, a low suspend, too low or too large for a meal without a carb count, or
                // insulin on board that projects a low); each of those asks for a carb count.
                // A limit, message or calculator rule firing here would be a defect: fail the test.
                if (is_bolus && e.rule != static_cast<uint16_t>(Rule::GlucoseLow) && e.rule != static_cast<uint16_t>(Rule::MealBelowThreshold) &&
                    e.rule != static_cast<uint16_t>(Rule::ProjectedLow) && e.rule != static_cast<uint16_t>(Rule::LowSuspendActive) &&
                    e.rule != static_cast<uint16_t>(Rule::MealUncountedCap))
                    ++unexplained;
                ++row.by_rule[rn];
                if (std::getenv("BG_VERBOSE"))
                    std::printf("    veto %s at %.0f min: cgm %d  %s\n", name.c_str(), e.therapy_ms / 60000.0, e.c, e.text);
                ++all_rules[rn];
            }
            if (k == EventKind::Delivery && (e.rule == static_cast<uint16_t>(Rule::LowGlucose) ||
                                             e.rule == static_cast<uint16_t>(Rule::PredictedLow)))
                ++row.suspends;
        }
        for (const TracePoint& t : r.trace) {
            ++row.minutes_total;
            if (t.mode == static_cast<uint8_t>(Mode::LowSuspend)) {
                ++row.minutes_suspended;
                if (t.cgm_mgdl <= 70) ++row.minutes_suspended_low;
            }
        }
        for (const AuditEvent& e : r.record.events)
            row.suspend_limit_hits += e.kind == static_cast<uint16_t>(EventKind::Delivery) && e.rule == static_cast<uint16_t>(Rule::SuspendTooLong);
        tot_min += row.minutes_total;
        tot_susp += row.minutes_suspended;
        tot_susp_low += row.minutes_suspended_low;
        for (const ReplayRow& rr : rec.rows) row.basal += rr.basal_cuh >= 0;
        total_b += row.boluses;
        total_v += row.vetoed;
        total_basal += row.basal;
        total_bv += row.basal_vetoed;
        rows.push_back(row);
        std::printf("%-16s boluses %3d accepted %3d vetoed %3d | basal changes %3d refused %2d | low-suspends %3d (%5d min)",
                    name.c_str(), row.boluses, row.accepted, row.vetoed, row.basal, row.basal_vetoed, row.suspends,
                    row.minutes_suspended);
        for (auto& kv : row.by_rule) std::printf("  %s=%d", kv.first.c_str(), kv.second);
        std::printf("\n");
    }
    std::printf("TIME basal held by low suspend %ld of %ld min (%.1f%%); sensor at or below 70 mg/dL for %ld of those\n",
                tot_susp, tot_min, tot_min ? 100.0 * tot_susp / tot_min : 0.0, tot_susp_low);
    std::printf("TOTAL boluses %d vetoed %d (%.1f%%) | basal changes %d refused %d\n", total_b, total_v,
                total_b ? 100.0 * total_v / total_b : 0.0, total_basal, total_bv);
    for (auto& kv : all_rules) std::printf("  %s %d\n", kv.first.c_str(), kv.second);
    if (!json_out.empty()) {
        FILE* f = std::fopen(json_out.c_str(), "w");
        if (f) {
            std::fprintf(f, "{\n  \"dataset\": \"ShanghaiT1DM (CC BY 4.0), pump recordings\",\n  \"recordings\": [\n");
            for (size_t i = 0; i < rows.size(); ++i) {
                const Row& w = rows[i];
                std::fprintf(f, "    {\"recording\": \"%s\", \"boluses\": %d, \"accepted\": %d, \"vetoed\": %d, \"basal_changes\": %d, "
                                "\"basal_refused\": %d, \"low_suspends\": %d, \"minutes_suspended\": %d, \"minutes_total\": %d, \"minutes_suspended_cgm_le_70\": %d, \"suspend_limit_hits\": %d, \"by_rule\": {",
                             w.rec.c_str(), w.boluses, w.accepted, w.vetoed, w.basal, w.basal_vetoed, w.suspends, w.minutes_suspended,
                             w.minutes_total, w.minutes_suspended_low, w.suspend_limit_hits);
                size_t k = 0;
                for (auto& kv : w.by_rule) std::fprintf(f, "%s\"%s\": %d", k++ ? ", " : "", kv.first.c_str(), kv.second);
                std::fprintf(f, "}}%s\n", i + 1 < rows.size() ? "," : "");
            }
            std::fprintf(f, "  ],\n  \"total_minutes\": %ld,\n  \"minutes_basal_held\": %ld,\n  \"minutes_basal_held_cgm_le_70\": %ld,\n",
                         tot_min, tot_susp, tot_susp_low);
            std::fprintf(f, "  \"replayed_boluses_are\": \"manual, meal of uncounted size (the dataset records no carbohydrate grams)\",\n");
            std::fprintf(f, "  \"total_boluses\": %d,\n  \"total_vetoed\": %d,\n  \"by_rule\": {", total_b, total_v);
            size_t k = 0;
            for (auto& kv : all_rules) std::fprintf(f, "%s\"%s\": %d", k++ ? ", " : "", kv.first.c_str(), kv.second);
            std::fprintf(f, "}\n}\n");
            std::fclose(f);
        }
    }
    if (unexplained) std::printf("FAIL: %d recorded boluses refused for a reason other than low glucose\n", unexplained);
    return unexplained ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
    std::string check_path, trace_path, out_path, json;
    bool do_sweep = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
        if (a == "--data") g_data = next();
        else if (a == "--check") check_path = next();
        else if (a == "--trace") trace_path = next();
        else if (a == "--out") out_path = next();
        else if (a == "--sweep") do_sweep = true;
        else if (a == "--screen") g_screen = true;
        else if (a == "--board") g_board = true;
        else if (a == "--json") json = next();
        else { std::fprintf(stderr, "unknown argument %s\n", a.c_str()); return 2; }
    }
    if (!check_path.empty()) return check(check_path);
    if (!trace_path.empty()) return trace(trace_path, out_path.empty() ? "trace.csv" : out_path);
    if (do_sweep) return sweep(json);
    std::fprintf(stderr, "usage: bg-sim --data DIR (--check S.scn [--screen] [--board] | --sweep [--json F] | --trace S.scn --out F)\n");
    return 2;
}
