// QNX real-time services for bolusguard: cycle-counter timing, SCHED_FIFO, tracelogger user
// events, slog2 audit log, memory locking and the security-type drop.
//
// Docs: ClockCycles https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/c/clockcycles.html
//       TraceEvent  https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/t/traceevent.html
//       slog2_register https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/s/slog2_register.html
//       secpol_transition_type https://www.qnx.com/developers/docs/8.0/com.qnx.doc.security.system/topic/secpol_transition_type.html
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <pthread.h>
#include <sched.h>
#include <secpol/secpol.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/slog2.h>
#include <sys/syspage.h>
#include <sys/trace.h>
#include <unistd.h>

#include "rt.h"

namespace bg::plat {

namespace {
slog2_buffer_t g_audit = nullptr;
bool g_slog_ok = false;
uint64_t g_cps = 0;
}  // namespace

int64_t now_wall_ms() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

uint64_t now_cycles() { return ClockCycles(); }

uint64_t cycles_to_ns(uint64_t c) {
    if (!g_cps) g_cps = SYSPAGE_ENTRY(qtime)->cycles_per_sec;
    // c * 1e9 / cps without overflowing for intervals up to minutes
    return (c / g_cps) * 1000000000ull + (c % g_cps) * 1000000000ull / g_cps;
}

bool set_fifo_priority(int prio) {
    struct sched_param sp;
    sp.sched_priority = prio;
    // Needs the "priority" ability for priorities above the unprivileged limit; the policy
    // grants it to bolusguard_t only.
    return pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp) == 0;
}

bool lock_memory() { return mlockall(MCL_CURRENT | MCL_FUTURE) == 0; }

void drop_privileges() {
    // Startup needed abilities (name attach, opening the pump for writing, raising priority).
    // From here on run as the derived runtime type the policy defines (bolusguard_t -> run).
    // After --user the process is no longer root, and settypeid is a root-only ability in
    // secure-users-cap.pol, so the transition would fail with EPERM. It is not needed then: a
    // non-root process keeps only the abilities granted with `nonroot` (prot_exec, map_fixed and
    // the explicit channel rules), so setuid/setgid/priority/settypeid are already gone. Measured
    // on target: the transition was the only EPERM after the drop.
    if (geteuid() != 0) {
        log_line(LogLevel::Info, "uid %d: root-only abilities shed by the uid drop; no type transition", static_cast<int>(geteuid()));
        return;
    }
    if (secpol_transition_type(nullptr, nullptr, 0) != 0) {
        log_line(LogLevel::Warning, "secpol_transition_type failed (%d); no security policy in force?", errno);
    }
}

void trace(int code, int a, int b) {
    // User simple event: visible in tracelogger output and the System Profiler timeline, with
    // the kernel's own timestamps next to the scheduling events around it.
    TraceEvent(_NTO_TRACE_INSERTSUSEREVENT, code, a, b);
}

void log_open(const char* name) {
    slog2_buffer_set_config_t cfg;
    memset(&cfg, 0, sizeof cfg);  // max_retries and anything added later start at zero
    cfg.buffer_set_name = name;
    cfg.num_buffers = 1;
    cfg.verbosity_level = SLOG2_INFO;
    cfg.buffer_config[0].buffer_name = "audit";
    cfg.buffer_config[0].num_pages = 16;  // 64 KB: hours of verdicts at replay rates
    g_slog_ok = slog2_register(&cfg, &g_audit, 0) == 0;
}

void log_line(LogLevel lvl, const char* fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    const uint8_t sev = lvl == LogLevel::Critical ? SLOG2_CRITICAL : lvl == LogLevel::Warning ? SLOG2_WARNING : SLOG2_INFO;
    if (g_slog_ok) slog2c(g_audit, 0, sev, buf);
    else fprintf(stderr, "%s\n", buf);
}

}  // namespace bg::plat
