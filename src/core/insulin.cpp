#include "insulin.h"

#include <cmath>

namespace bg {

double iob_fraction(double t, double td, double tp) {
    if (t <= 0.0) return 1.0;
    if (t >= td) return 0.0;
    const double tau = tp * (1.0 - tp / td) / (1.0 - 2.0 * tp / td);
    const double a = 2.0 * tau / td;
    const double s = 1.0 / (1.0 - a + (1.0 + a) * std::exp(-td / tau));
    const double f = 1.0 - s * (1.0 - a) * ((t * t / (tau * td * (1.0 - a)) - t / tau - 1.0) * std::exp(-t / tau) + 1.0);
    if (f < 0.0) return 0.0;
    if (f > 1.0) return 1.0;
    return f;
}

void BolusLedger::add(int64_t t_ms, int32_t cu) {
    if (cu <= 0) return;
    e_[head_] = Entry{t_ms, cu};
    head_ = (head_ + 1) % kCap;
    if (n_ < kCap) ++n_;
}

void BolusLedger::remove(int64_t t_ms, int32_t cu) {
    for (int i = 0; i < n_; ++i) {
        Entry& x = e_[(head_ - 1 - i + kCap) % kCap];
        if (x.t_ms == t_ms && x.cu == cu) { x.cu = 0; return; }
    }
}

int32_t BolusLedger::iob_cu(int64_t now_ms) const {
    double sum = 0.0;
    for (int i = 0; i < n_; ++i) {
        const Entry& x = e_[(head_ - 1 - i + kCap) % kCap];
        const double age_min = static_cast<double>(now_ms - x.t_ms) / 60000.0;
        if (age_min >= dia_) continue;
        sum += x.cu * iob_fraction(age_min, dia_, peak_);
    }
    return static_cast<int32_t>(std::lround(sum));
}

int32_t BolusLedger::matched_cu(int64_t now_ms, int32_t absorb_min) const {
    double sum = 0.0;
    for (int i = 0; i < n_; ++i) {
        const Entry& x = e_[(head_ - 1 - i + kCap) % kCap];
        const double age = static_cast<double>(now_ms - x.t_ms) / 60000.0;
        if (age >= absorb_min || age >= dia_) continue;
        const double ins = iob_fraction(age, dia_, peak_);
        const double carb = age <= 0 ? 1.0 : 1.0 - age / absorb_min;
        sum += x.cu * (ins < carb ? ins : carb);
    }
    return static_cast<int32_t>(std::lround(sum));
}

int32_t BolusLedger::sum_since_cu(int64_t since_ms) const {
    int32_t s = 0;
    for (int i = 0; i < n_; ++i) {
        const Entry& x = e_[(head_ - 1 - i + kCap) % kCap];
        if (x.t_ms >= since_ms) s += x.cu;
    }
    return s;
}

void CarbLedger::add(int64_t t_ms, int32_t grams) {
    if (grams <= 0) return;
    e_[head_] = Entry{t_ms, grams};
    head_ = (head_ + 1) % kCap;
    if (n_ < kCap) ++n_;
}

void CarbLedger::remove(int64_t t_ms, int32_t grams) {
    for (int i = 0; i < n_; ++i) {
        Entry& x = e_[(head_ - 1 - i + kCap) % kCap];
        if (x.t_ms == t_ms && x.g == grams) { x.g = 0; return; }
    }
}

int32_t CarbLedger::cob_g(int64_t now_ms) const {
    double sum = 0;
    for (int i = 0; i < n_; ++i) {
        const Entry& x = e_[(head_ - 1 - i + kCap) % kCap];
        const double age = static_cast<double>(now_ms - x.t_ms) / 60000.0;
        if (age < 0 || age >= absorb_) continue;
        sum += x.g * (1.0 - age / absorb_);
    }
    return static_cast<int32_t>(std::lround(sum));
}

int64_t RateIntegrator::advance(int64_t t_ms, int32_t rate_cuh) {
    if (t_ms <= last_ms_) return 0;
    const int64_t dt = t_ms - last_ms_;
    last_ms_ = t_ms;
    if (rate_cuh <= 0) return 0;
    // cU/h * ms -> mU:  rate_cuh * 10 [mU/h] * dt [ms] / 3,600,000 [ms/h]
    const int64_t num = static_cast<int64_t>(rate_cuh) * 10 * dt + rem_;
    rem_ = num % 3600000;
    return num / 3600000;
}

void DayTotal::add(int64_t t_ms, int64_t mu) {
    if (mu == 0) return;  // negative values take back a booking
    const int64_t b = t_ms / kBucketMs;
    const int slot = static_cast<int>(b % kBuckets);
    if (idx_[slot] != b) { idx_[slot] = b; mu_[slot] = 0; }
    mu_[slot] += mu;
}

int64_t DayTotal::total_mu(int64_t now_ms) const {
    const int64_t nb = now_ms / kBucketMs;
    int64_t s = 0;
    for (int i = 0; i < kBuckets; ++i)
        if (idx_[i] > nb - kBuckets && idx_[i] <= nb) s += mu_[i];
    return s;
}

}  // namespace bg
