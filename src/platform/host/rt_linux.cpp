// Host versions of the real-time services. Linux runs these processes for tests only; nothing
// measured here is a QNX number.
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <sched.h>
#include <string>

#include "ipc.h"
#include "rt.h"

namespace bg::plat {

namespace {
FILE* g_log = nullptr;
std::string g_name = "bolusguard";
}

int64_t now_wall_ms() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

uint64_t now_cycles() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000000000ull + static_cast<uint64_t>(ts.tv_nsec);
}

uint64_t cycles_to_ns(uint64_t c) { return c; }

bool set_fifo_priority(int prio) {
    sched_param sp{};
    sp.sched_priority = prio;
    return sched_setscheduler(0, SCHED_FIFO, &sp) == 0;
}

void drop_privileges() {}

void trace(int, int, int) {}

void log_open(const char* name) {
    g_name = name;
    const std::string path = std::string(run_dir()) + "/" + name + ".audit.log";
    g_log = std::fopen(path.c_str(), "a");
}

void log_line(LogLevel lvl, const char* fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    const char* tag = lvl == LogLevel::Critical ? "CRIT" : lvl == LogLevel::Warning ? "WARN" : "INFO";
    if (g_log) {
        std::fprintf(g_log, "%lld %s %s %s\n", static_cast<long long>(now_wall_ms()), g_name.c_str(), tag, buf);
        std::fflush(g_log);
    }
    if (std::getenv("BG_LOG_STDERR")) std::fprintf(stderr, "%s %s %s\n", g_name.c_str(), tag, buf);
}

bool lock_memory() { return true; }  // tests on the host do not need resident pages

}  // namespace bg::plat
