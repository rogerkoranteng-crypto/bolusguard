// Clinical and timing limits. Loaded from a profile file of `key = integer` lines; anything that
// does not parse, is unknown, or is out of range stops bolusguard from starting.
#pragma once
#include <cstdint>
#include <string>

namespace bg {

struct Policy {
    // bolus
    int32_t max_bolus_cu = 1000;          // 10 U
    int32_t max_iob_cu = 1500;            // bolus insulin on board after this bolus
    int32_t max_bolus_1h_cu = 1500;       // accepted bolus insulin in any 60 minutes
    int32_t max_total_24h_cu = 6000;      // bolus + basal in any 24 hours
    int32_t bolus_min_bg_mgdl = 70;       // refuse any bolus at or below this CGM value
    int32_t projected_floor_mgdl = 70;
    int32_t meal_min_bg_mgdl = 80;        // uncounted meal bolus only at or above this CGM
    int32_t max_uncounted_meal_cu = 500;  // full cap for a meal without a carb count (profiles: 0.3 x TDD)
    int32_t uncounted_full_cap_bg_mgdl = 150;  // the cap rises from a quarter at meal_min_bg to full here
    // patient factors (for projection and independent recomputation)
    int32_t isf_mgdl_per_u = 50;
    int32_t icr_g_per_u = 15;
    int32_t target_mgdl = 110;
    int32_t calc_tol_cu = 50;             // allowed calculator disagreement: max(tol, pct)
    int32_t calc_tol_pct = 20;
    int32_t iob_tol_cu = 50;
    // basal
    int32_t max_basal_cuh = 200;          // 2 U/h
    // low-glucose suspend
    int32_t suspend_at_mgdl = 70;
    int32_t predicted_suspend_mgdl = 80;
    int32_t predict_horizon_min = 30;
    int32_t resume_at_mgdl = 90;
    int32_t min_suspend_min = 30;
    int32_t max_suspend_min = 120;
    // sensor
    int32_t cgm_stale_min = 35;           // 15-minute sensor: two missed readings plus margin
    int32_t bg_input_max_age_min = 20;
    int32_t bg_match_tol_mgdl = 10;
    // insulin action (regular human insulin in the replay data)
    int32_t dia_min = 360;
    int32_t peak_min = 150;
    int32_t carb_absorb_min = 180;
    // controller liveness, wall clock
    int32_t heartbeat_deadline_ms = 1500;
    int32_t cmd_max_age_ms = 2000;
    int32_t holdover_min = 30;            // keep last safe basal this long without a controller
    int32_t crashloop_limit = 3;          // restarts ...
    int32_t crashloop_window_ms = 60000;  // ... within this wall-clock window
    // message hygiene
    int32_t malformed_limit = 3;
    int32_t malformed_window_ms = 10000;
    // pump cross-check
    int32_t runaway_tol_cu = 20;
    int32_t pump_keepalive_ms = 200;      // bolusguard refreshes the pump at least this often
};

struct PolicyLoad {
    bool ok = false;
    std::string error;  // first problem found, with line number
};

PolicyLoad load_policy_text(const std::string& text, Policy& out);
PolicyLoad load_policy_file(const std::string& path, Policy& out);
// Cross-field checks (also run by the loaders).
PolicyLoad check_policy(const Policy& p);

}  // namespace bg
