// Access to the pump driver. On QNX: open("/dev/pump0") and devctl() on the resource manager
// in src/platform/qnx/pumpd_resmgr.cpp. On the host: the same requests over a socket to
// src/platform/host/pumpd_host.cpp.
#pragma once
#include <cstdint>
#include <memory>

#include "supervisor.h"

namespace bg::plat {

// Status block returned by the driver (DCMD_PUMP_STATUS).
struct PumpWireStatus {
    int64_t delivered_total_mu;  // motor encoder
    int64_t counted_mu;          // motor step counter
    int64_t requested_mu;        // everything it was asked to deliver
    int64_t reservoir_mu;
    int64_t therapy_ms;          // the driver's view of the therapy clock
    int32_t basal_cuh;
    int32_t bolus_remaining_cu;
    uint8_t running;
    uint8_t deadman_tripped;
    uint8_t writer_attached;     // a supervisor has the device open for writing
    uint8_t supervisor_losses;   // times the last writer closed (saturates at 255); pumpd lifetime
    int32_t overdelivery_pct;
};
static_assert(sizeof(PumpWireStatus) == 56, "pump status layout");

struct PumpHistory {
    int32_t count;
    int32_t reserved;
    BolusRecord rec[32];
};

enum PumpOpCode : uint32_t {
    POP_SET_BASAL = 1,
    POP_BOLUS = 2,
    POP_STOP = 3,
    POP_KEEPALIVE = 4,
    POP_STATUS = 5,
    POP_HISTORY = 6,
};

class PumpPort {
public:
    virtual ~PumpPort() = default;
    // write=true asks for command access; the driver refuses it to anything but bolusguard.
    // Returns nullptr and sets *err (errno) on failure.
    static std::unique_ptr<PumpPort> open(const char* path, bool write, int* err);

    virtual int set_basal(int32_t cuh) = 0;  // 0 or -errno
    virtual int bolus(int32_t cu) = 0;
    virtual int stop() = 0;
    virtual int keepalive() = 0;
    virtual int status(PumpWireStatus& out) = 0;
    virtual int history(PumpHistory& out) = 0;
    // Kernel connection id (QNX: the fd, which is a coid), to recognise its death pulse; -1 on host.
    virtual int connection_id() const = 0;
};

inline PumpStatus to_status(const PumpWireStatus& w) {
    PumpStatus s;
    s.valid = true;
    s.running = w.running != 0;
    s.basal_cuh = w.basal_cuh;
    s.bolus_remaining_cu = w.bolus_remaining_cu;
    s.delivered_total_mu = w.delivered_total_mu;
    s.deadman_tripped = w.deadman_tripped != 0;
    return s;
}

}  // namespace bg::plat
