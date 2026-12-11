// Insulin bookkeeping kept by bolusguard itself, independent of whatever the controller believes.
#pragma once
#include <array>
#include <cstdint>

namespace bg {

// Fraction of a dose still active t minutes after delivery. Exponential activity curve with a
// peak time and a total duration of action (the curve used by oref0 and Loop; derivation in
// docs/INSULIN-MODEL.md).
double iob_fraction(double t_min, double dia_min, double peak_min);

class BolusLedger {
public:
    static constexpr int kCap = 96;
    void configure(int32_t dia_min, int32_t peak_min) { dia_ = dia_min; peak_ = peak_min; }
    void add(int64_t t_ms, int32_t cu);
    void remove(int64_t t_ms, int32_t cu);  // undo the newest matching add
    int32_t iob_cu(int64_t now_ms) const;
    int32_t sum_since_cu(int64_t since_ms) const;  // boluses with t >= since
    // Insulin still active that is matched by its meal's carbs still absorbing (linear over
    // absorb_min): per dose, min(insulin remaining, carbs remaining).
    int32_t matched_cu(int64_t now_ms, int32_t absorb_min) const;
    void clear() { n_ = 0; head_ = 0; }
    int count() const { return n_; }

private:
    struct Entry { int64_t t_ms; int32_t cu; };
    std::array<Entry, kCap> e_{};
    int n_ = 0, head_ = 0;
    int32_t dia_ = 360, peak_ = 150;
};

// Carbohydrate declared with accepted boluses, absorbed linearly over absorb_min. Used only to
// avoid counting a meal's insulin against glucose without counting the meal.
class CarbLedger {
public:
    static constexpr int kCap = 32;
    void configure(int32_t absorb_min) { absorb_ = absorb_min; }
    void add(int64_t t_ms, int32_t grams);
    void remove(int64_t t_ms, int32_t grams);
    int32_t cob_g(int64_t now_ms) const;

private:
    struct Entry { int64_t t_ms; int32_t g; };
    std::array<Entry, kCap> e_{};
    int n_ = 0, head_ = 0;
    int32_t absorb_ = 180;
};

// Integrates a piecewise-constant rate exactly, in milli-units, carrying the remainder so long
// runs do not drift. Shared by the supervisor (what it commanded) and the pump model (what the
// motor did), so a healthy pair agrees to the milli-unit in simulation.
class RateIntegrator {
public:
    void reset(int64_t t_ms) { last_ms_ = t_ms; rem_ = 0; }
    // Advance to t_ms at rate cu/h; returns milli-units delivered in the interval.
    int64_t advance(int64_t t_ms, int32_t rate_cuh);
    int64_t last_ms() const { return last_ms_; }

private:
    int64_t last_ms_ = 0;
    int64_t rem_ = 0;  // numerator remainder, units of (cU/h * ms * 10)
};

// Rolling 24-hour delivery total in 15-minute buckets.
class DayTotal {
public:
    void add(int64_t t_ms, int64_t mu);
    int64_t total_mu(int64_t now_ms) const;

private:
    static constexpr int kBuckets = 96;
    static constexpr int64_t kBucketMs = 15 * 60 * 1000;
    std::array<int64_t, kBuckets> mu_{};
    std::array<int64_t, kBuckets> idx_{};  // absolute bucket index stored in each slot
};

}  // namespace bg
