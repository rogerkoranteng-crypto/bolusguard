// In-process simulator: controller, supervisor, pump and sensor as objects on one simulated
// timeline, with the scenario's process-level faults (crash, hang, supervisor kill, motor
// fault, sensor loss) modelled the way the QNX processes experience them. Deterministic, so it
// is the unit-level proof for every scenario; bg-e2e repeats the same scenarios with real
// processes.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "controller.h"
#include "policy.h"
#include "pump_model.h"
#include "replay.h"
#include "scenario.h"

namespace bg {

struct SimOptions {
    int32_t speed = 600;           // therapy ms per wall ms
    int32_t step_wall_ms = 10;
    int32_t ctl_restart_ms = 150;  // how long slm takes to respawn a dead controller
    ControllerProfile controller;
    PumpConfig pump;
};

// Trace/snapshot mode value for minutes when no supervisor was running.
constexpr uint8_t kModeSupervisorDown = 255;

struct TracePoint {
    int32_t minute;
    int32_t cgm_mgdl;
    int32_t iob_cu;
    int32_t basal_cuh;
    int64_t delivered_mu;
    uint8_t mode;
};

struct SimResult {
    RunRecord record;
    Judgement judgement;
    std::vector<TracePoint> trace;  // one per therapy minute
    std::vector<StatusSnapshot> snapshots;  // supervisor status at each trace point (empty while it is down)
    int commands_sent = 0;
};

SimResult run_sim(const Scenario& sc, const Recording& rec, const Policy& policy, const SimOptions& opt);

// Profile text with the scenario's `policy` lines applied on top (they replace same-named keys).
std::string merge_policy_text(const std::string& profile_text, const std::string& overrides);

// Profile file + scenario overrides -> policy. Overrides win.
bool policy_for(const std::string& profile_path, const Scenario& sc, Policy& out, std::string& err);

}  // namespace bg
