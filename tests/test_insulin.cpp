#include <cmath>

#include "insulin.h"
#include "expect.h"

using namespace bg;

TEST(iob_curve_starts_full_ends_empty_and_falls) {
    CHECK(std::fabs(iob_fraction(0, 360, 150) - 1.0) < 1e-9);
    CHECK(iob_fraction(360, 360, 150) == 0.0);
    double prev = 1.0;
    for (int t = 5; t <= 360; t += 5) {
        const double f = iob_fraction(t, 360, 150);
        CHECK(f <= prev + 1e-12);
        prev = f;
    }
    // About half the dose is still active at the peak of activity for this curve shape.
    const double at_peak = iob_fraction(150, 360, 150);
    CHECK(at_peak > 0.4 && at_peak < 0.75);
}

TEST(ledger_sums_and_ages_out) {
    BolusLedger l;
    l.configure(360, 150);
    l.add(0, 500);
    l.add(30 * 60000, 300);
    CHECK_EQ(l.iob_cu(30 * 60000), 300 + static_cast<int32_t>(std::lround(500 * iob_fraction(30, 360, 150))));
    CHECK_EQ(l.iob_cu(7 * 60 * 60000), 0);
    CHECK_EQ(l.sum_since_cu(10 * 60000), 300);
}

TEST(rate_integrator_is_exact_over_many_small_steps) {
    RateIntegrator a, b;
    a.reset(0);
    b.reset(0);
    int64_t sum = 0;
    for (int64_t t = 7; t <= 3600000; t += 7) sum += a.advance(t, 85);  // 0.85 U/h in 7 ms steps
    sum += a.advance(3600000, 85);
    const int64_t once = b.advance(3600000, 85);
    CHECK_EQ(once, 850);
    CHECK(std::llabs(sum - once) <= 1);
}

TEST(day_total_rolls_over_24_hours) {
    DayTotal d;
    d.add(0, 1000);
    d.add(12 * 3600000LL, 2000);
    CHECK_EQ(d.total_mu(12 * 3600000LL), 3000);
    CHECK_EQ(d.total_mu(25 * 3600000LL), 2000);
    CHECK_EQ(d.total_mu(37 * 3600000LL), 0);
}
