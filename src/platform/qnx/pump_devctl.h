// devctl() commands for /dev/pump0. Data structures are in ../pump_port.h.
// The command number is 8 bits (devctl.h builds (class << 8) + cmd), so they stay in 0x01..0xFF.
#pragma once
#include <devctl.h>
#include <stdint.h>

#include "pump_port.h"

#define DCMD_PUMP_SET_BASAL __DIOT(_DCMD_MISC, 0x01, int32_t)   // cU/h
#define DCMD_PUMP_BOLUS     __DIOT(_DCMD_MISC, 0x02, int32_t)   // cU
#define DCMD_PUMP_STOP      __DION(_DCMD_MISC, 0x03)
#define DCMD_PUMP_KEEPALIVE __DION(_DCMD_MISC, 0x04)
#define DCMD_PUMP_STATUS    __DIOF(_DCMD_MISC, 0x05, bg::plat::PumpWireStatus)
#define DCMD_PUMP_HISTORY   __DIOF(_DCMD_MISC, 0x06, bg::plat::PumpHistory)
