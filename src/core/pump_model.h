// Simulated pump motor. pumpd wraps this behind /dev/pump0; the simulator calls it directly.
//
// The pump has its own last line of defence that does not depend on bolusguard being correct:
// a dead-man timer. If no command or keepalive arrives within deadman_ms (wall clock), the motor
// stops and stays stopped until bolusguard commands it again.
#pragma once
#include <array>
#include <cstdint>

#include "insulin.h"
#include "supervisor.h"

namespace bg {

struct PumpConfig {
    int32_t bolus_speed_cu_per_min = 150;  // 1.5 U per minute
    int32_t deadman_ms = 1000;
    int32_t hw_max_bolus_cu = 2500;        // the motor refuses anything bigger, whatever it is told
    int32_t hw_max_basal_cuh = 1500;
    int64_t reservoir_mu = 200000;          // 200 U
};

enum class PumpErr : int { Ok = 0, Busy = 16 /*EBUSY*/, Invalid = 22 /*EINVAL*/, Empty = 28 /*ENOSPC*/ };

class PumpModel {
public:
    explicit PumpModel(const PumpConfig& cfg = PumpConfig()) : cfg_(cfg) {}

    void reset(Clock c);
    PumpErr set_basal(int32_t cuh, Clock c);
    PumpErr bolus(int32_t cu, Clock c);
    PumpErr stop(Clock c);
    void keepalive(Clock c);
    void advance(Clock c);
    // Stop now and latch deadman_tripped, as the dead-man does. Used by the driver's stall
    // watchdog when its own motor tick has stopped running. Returns false if already stopped.
    bool trip(Clock c);

    PumpStatus status() const;
    int history(BolusRecord* out, int cap) const;  // most recent last

    // Fault injection: the motor delivers this percentage of what it counts (100 = healthy).
    void set_overdelivery_pct(int pct) { overdelivery_pct_ = pct; }
    void set_reservoir_mu(int64_t mu) { reservoir_mu_ = mu; }
    int64_t reservoir_mu() const { return reservoir_mu_; }
    // What the motor's own step counter believes it moved (delivered_total is the encoder).
    int64_t counted_mu() const { return counted_mu_; }
    // Insulin the motor was asked for: basal as counted plus every bolus requested in full.
    int64_t requested_mu() const { return requested_mu_; }
    int32_t last_bolus_size_cu() const { return last_bolus_cu_; }

private:
    void deliver(int64_t mu);

    PumpConfig cfg_;
    bool running_ = false;
    bool deadman_tripped_ = false;
    int32_t basal_cuh_ = 0;
    int64_t bolus_remaining_mu_ = 0;
    int64_t delivered_mu_ = 0;
    int64_t reservoir_mu_ = 0;
    int64_t last_keepalive_wall_ = 0;
    int overdelivery_pct_ = 100;
    int32_t last_bolus_cu_ = 0;
    RateIntegrator basal_int_;
    RateIntegrator bolus_int_;
    int64_t over_rem_ = 0;
    int64_t counted_mu_ = 0;
    int64_t requested_mu_ = 0;

    static constexpr int kHist = 64;
    std::array<BolusRecord, kHist> hist_{};
    int n_hist_ = 0, hhead_ = 0;
    int cur_hist_ = -1;
    int64_t cur_bolus_delivered_mu_ = 0;
};

}  // namespace bg
