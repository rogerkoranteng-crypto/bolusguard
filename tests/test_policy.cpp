#include "policy.h"
#include "expect.h"

using namespace bg;

TEST(default_policy_is_consistent) { CHECK(check_policy(Policy()).ok); }

TEST(profile_overrides_defaults) {
    Policy p;
    const PolicyLoad r = load_policy_text("max_bolus_cu = 800  # 8 U\nisf_mgdl_per_u=40\n", p);
    CHECK(r.ok);
    CHECK_EQ(p.max_bolus_cu, 800);
    CHECK_EQ(p.isf_mgdl_per_u, 40);
    CHECK_EQ(p.max_basal_cuh, Policy().max_basal_cuh);
}

TEST(profile_refuses_decimals_commas_and_junk) {
    Policy p;
    CHECK(!load_policy_text("max_bolus_cu = 2,5\n", p).ok);
    CHECK(!load_policy_text("max_bolus_cu = 2.5\n", p).ok);
    CHECK(!load_policy_text("max_bolus_cu = 1e3\n", p).ok);
    CHECK(!load_policy_text("max_bolus_cu = \n", p).ok);
    CHECK(!load_policy_text("max_bolus = 500\n", p).ok);
    CHECK(!load_policy_text("max_bolus_cu = 500\nmax_bolus_cu = 600\n", p).ok);
    CHECK(!load_policy_text("max_bolus_cu = 99999\n", p).ok);
    CHECK(!load_policy_text("max_bolus_cu 500\n", p).ok);
}

TEST(profile_cross_checks) {
    Policy p;
    CHECK(!load_policy_text("dia_min = 240\npeak_min = 150\n", p).ok);
    CHECK(!load_policy_text("max_iob_cu = 500\nmax_bolus_cu = 1000\n", p).ok);
    CHECK(!load_policy_text("suspend_at_mgdl = 100\nresume_at_mgdl = 90\n", p).ok);
}

TEST(failed_load_leaves_output_untouched) {
    Policy p;
    p.max_bolus_cu = 777;
    CHECK(!load_policy_text("max_bolus_cu = 900\nbogus = 1\n", p).ok);
    CHECK_EQ(p.max_bolus_cu, 777);
}
