#include "pump_model.h"

namespace bg {

void PumpModel::reset(Clock c) {
    running_ = false;
    deadman_tripped_ = false;
    basal_cuh_ = 0;
    bolus_remaining_mu_ = 0;
    delivered_mu_ = 0;
    counted_mu_ = 0;
    requested_mu_ = 0;
    reservoir_mu_ = cfg_.reservoir_mu;
    last_keepalive_wall_ = c.wall_ms;
    basal_int_.reset(c.therapy_ms);
    bolus_int_.reset(c.therapy_ms);
    n_hist_ = hhead_ = 0;
    cur_hist_ = -1;
}

void PumpModel::deliver(int64_t mu) {
    if (mu <= 0) return;
    counted_mu_ += mu;
    // An over-delivering motor (fault) pushes more insulin than its own counter thinks it moved.
    // The delivered counter here is the independent encoder reading bolusguard checks against.
    const int64_t num = mu * overdelivery_pct_ + over_rem_;
    int64_t out = num / 100;
    over_rem_ = num % 100;
    if (out > reservoir_mu_) out = reservoir_mu_;
    reservoir_mu_ -= out;
    delivered_mu_ += out;
}

bool PumpModel::trip(Clock c) {
    if (!running_ || deadman_tripped_) return false;
    // Book what the motor moved up to now, then stop it.
    advance(c);
    if (!running_) return false;  // the dead-man got there first
    running_ = false;
    deadman_tripped_ = true;
    bolus_remaining_mu_ = 0;
    cur_hist_ = -1;
    basal_cuh_ = 0;
    return true;
}

void PumpModel::advance(Clock c) {
    if (running_ && c.wall_ms - last_keepalive_wall_ > cfg_.deadman_ms) {
        // Supervisor silent: stop everything and remember why.
        basal_int_.advance(c.therapy_ms, basal_cuh_);
        running_ = false;
        deadman_tripped_ = true;
        bolus_remaining_mu_ = 0;
        cur_hist_ = -1;
        basal_cuh_ = 0;
    }
    const int64_t basal = basal_int_.advance(c.therapy_ms, running_ ? basal_cuh_ : 0);
    requested_mu_ += basal;
    deliver(basal);
    if (bolus_remaining_mu_ > 0) {
        int64_t b = bolus_int_.advance(c.therapy_ms, cfg_.bolus_speed_cu_per_min * 60);
        if (b > bolus_remaining_mu_) b = bolus_remaining_mu_;
        bolus_remaining_mu_ -= b;
        const int64_t before = delivered_mu_;
        deliver(b);
        cur_bolus_delivered_mu_ += delivered_mu_ - before;
        if (cur_hist_ >= 0) hist_[cur_hist_].cu = static_cast<int32_t>(cur_bolus_delivered_mu_ / 10);
        if (bolus_remaining_mu_ == 0) cur_hist_ = -1;
    } else {
        bolus_int_.reset(c.therapy_ms);
    }
}

PumpErr PumpModel::set_basal(int32_t cuh, Clock c) {
    if (cuh < 0 || cuh > cfg_.hw_max_basal_cuh) return PumpErr::Invalid;
    advance(c);
    last_keepalive_wall_ = c.wall_ms;
    basal_cuh_ = cuh;
    running_ = true;  // motor enabled; a zero rate simply moves nothing
    deadman_tripped_ = false;
    return PumpErr::Ok;
}

PumpErr PumpModel::bolus(int32_t cu, Clock c) {
    if (cu <= 0 || cu > cfg_.hw_max_bolus_cu) return PumpErr::Invalid;
    advance(c);
    last_keepalive_wall_ = c.wall_ms;
    if (bolus_remaining_mu_ > 0) return PumpErr::Busy;
    if (deadman_tripped_ || !running_) return PumpErr::Invalid;
    if (reservoir_mu_ < static_cast<int64_t>(cu) * 10) return PumpErr::Empty;
    bolus_remaining_mu_ = static_cast<int64_t>(cu) * 10;
    requested_mu_ += bolus_remaining_mu_;
    bolus_int_.reset(c.therapy_ms);
    last_bolus_cu_ = cu;
    hist_[hhead_] = BolusRecord{c.therapy_ms, 0};
    cur_hist_ = hhead_;
    cur_bolus_delivered_mu_ = 0;
    hhead_ = (hhead_ + 1) % kHist;
    if (n_hist_ < kHist) ++n_hist_;
    return PumpErr::Ok;
}

PumpErr PumpModel::stop(Clock c) {
    advance(c);
    last_keepalive_wall_ = c.wall_ms;
    basal_cuh_ = 0;
    bolus_remaining_mu_ = 0;
    cur_hist_ = -1;
    return PumpErr::Ok;
}

void PumpModel::keepalive(Clock c) {
    advance(c);
    last_keepalive_wall_ = c.wall_ms;
}

PumpStatus PumpModel::status() const {
    PumpStatus s;
    s.valid = true;
    s.running = running_;
    s.basal_cuh = running_ ? basal_cuh_ : 0;
    s.bolus_remaining_cu = static_cast<int32_t>((bolus_remaining_mu_ + 9) / 10);
    s.delivered_total_mu = delivered_mu_;
    s.deadman_tripped = deadman_tripped_;
    return s;
}

int PumpModel::history(BolusRecord* out, int cap) const {
    const int n = n_hist_ < cap ? n_hist_ : cap;
    for (int i = 0; i < n; ++i) out[i] = hist_[(hhead_ - n + i + kHist) % kHist];
    return n;
}

}  // namespace bg
