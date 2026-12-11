// Request format between the host pump client and pumpd_host. QNX uses devctl() codes instead
// (src/platform/qnx/pump_devctl.h).
#pragma once
#include <cstdint>

namespace bg::plat {

enum : uint32_t { HOST_POP_OPEN_WRITE = 100, HOST_POP_OPEN_READ = 101 };

struct HostPumpReq {
    uint32_t op;  // PumpOpCode or HOST_POP_OPEN_*
    int32_t value;
};

}  // namespace bg::plat
