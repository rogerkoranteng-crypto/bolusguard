// Real-time and system services: clocks, scheduling, trace markers, the audit log, memory locking and
// the security-policy type transition. QNX: src/platform/qnx/rt_qnx.cpp. Host: rt_linux.cpp.
#pragma once
#include <cstdint>

namespace bg::plat {

int64_t now_wall_ms();       // CLOCK_MONOTONIC in ms
uint64_t now_cycles();       // ClockCycles() on QNX, ns on the host
uint64_t cycles_to_ns(uint64_t cycles);

// SCHED_FIFO at prio. Returns false (and leaves the policy alone) if not permitted.
bool set_fifo_priority(int prio);

// Lock every current and future page in RAM (mlockall on QNX), so a safety process never waits
// on the disk driver to page in code or stack. Call before the uid drop: it needs the mem_lock
// ability. Returns false if refused.
bool lock_memory();

// Drop to the runtime security type (secpol_transition_type(NULL, NULL, 0) on QNX).
void drop_privileges();

// User trace events for tracelogger / System Profiler.
enum TraceCode : int {
    TR_CMD_RECEIVED = 100,  // a = seq
    TR_VERDICT = 101,       // a = seq, b = verdict << 16 | rule
    TR_PUMP_STOP = 102,
    TR_DEADLINE = 103,      // a = which (1 heartbeat, 2 therapy)
    TR_CONTROLLER_DIED = 104,
    TR_LOW_SUSPEND = 105,
};
void trace(int code, int a, int b);

// Audit log: slog2 on QNX ("bolusguard" buffer set), a text file + stderr on the host.
enum class LogLevel { Info, Warning, Critical };
void log_open(const char* name);
void log_line(LogLevel lvl, const char* fmt, ...) __attribute__((format(printf, 2, 3)));


}  // namespace bg::plat
