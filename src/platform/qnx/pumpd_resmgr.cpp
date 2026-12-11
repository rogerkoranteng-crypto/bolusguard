// pumpd: the pump motor driver as a QNX resource manager at /dev/pump0.
//
//   cat /dev/pump0                      human-readable status (anyone the policy lets read)
//   devctl(fd, DCMD_PUMP_*, ...)        commands, only on a write open
//
// Who may write is decided twice:
//   1. the security policy: only bolusguard_t has a channel-connect rule to pumpd_t at all, and
//      io_open() checks the custom permission pump:command with secpol_check_permission();
//   2. pumpd allows one writer at a time, so a second "supervisor" cannot appear beside the
//      real one.
// The motor's dead-man stop runs from pumpd's own timer pulse and does not depend on any
// client: if the writer stops refreshing for deadman_ms, delivery stops.
//
// Stall watchdog: a second thread at a priority above everything else on the insulin path
// (default 100; pumpd 55, bolusguard 50) checks every 5 ms that the 5 ms motor tick is still
// running. If the tick has been silent for --watchdog-ms (default 20), something is holding the
// driver off the CPU (a runaway higher-priority thread, root or granted the priority ability),
// and the watchdog stops the motor and latches deadman_tripped, which bolusguard reports as an
// alarm. The pump model is shared between the two threads under a priority-inheritance mutex, so
// a starved holder is boosted to the watchdog's priority while it finishes.
//
// Docs: Writing a Resource Manager https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.resmgr/topic/about.html
//       secpol_resmgr_attach https://www.qnx.com/developers/docs/8.0/com.qnx.doc.security.system/topic/secpol_resmgr_attach.html
//       pulse_attach https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/p/pulse_attach.html
// The handlers take the default iofunc attribute and OCB; without these the resmgr headers type
// them as void* in C++ (sys/resmgr.h).
struct _iofunc_attr;
struct _iofunc_ocb;
#define RESMGR_HANDLE_T struct _iofunc_attr
#define RESMGR_OCB_T struct _iofunc_ocb

#include <atomic>
#include <unistd.h>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <devctl.h>
#include <pthread.h>
#include <sched.h>
#include <secpol/secpol.h>
#include <sys/dispatch.h>
#include <sys/iofunc.h>
#include <sys/neutrino.h>

#include "../../apps/common.h"
#include "pump_devctl.h"
#include "pump_model.h"
#include "rt.h"
#include "scenario.h"

using namespace bg;
using namespace bg::plat;

namespace {

PumpModel* g_pump = nullptr;
app::TimeBase g_tb;
Scenario g_sc;
bool g_have_sc = false;
size_t g_next_action = 0;
int g_writers = 0;
int g_supervisor_losses = 0;  // last writer gone: a supervisor exited or was killed
bool g_was_tripped = false;
int32_t g_deadman_ms = 1000;
secpol_permission_t* g_perm_command = nullptr;
secpol_permission_t* g_perm_status = nullptr;
uint32_t g_self_type = 0;  // pumpd_t, looked up before the type drop

// Shared with the stall watchdog thread.
pthread_mutex_t g_lock;
std::atomic<int64_t> g_last_tick_ms{0};
std::atomic<int64_t> g_worst_tick_gap_ms{0};
std::atomic<int64_t> g_worst_watchdog_late_ms{0};
std::atomic<int> g_stall_trips{0};
int64_t g_watchdog_ms = 20;

struct Locked {
    Locked() { pthread_mutex_lock(&g_lock); }
    ~Locked() { pthread_mutex_unlock(&g_lock); }
    Locked(const Locked&) = delete;
    Locked& operator=(const Locked&) = delete;
};

resmgr_connect_funcs_t g_connect;
resmgr_io_funcs_t g_io;
iofunc_attr_t g_attr;

int io_open(resmgr_context_t* ctp, io_open_t* msg, RESMGR_HANDLE_T* handle, void* extra) {
    const bool want_write = (msg->connect.ioflag & _IO_FLAG_WR) != 0;
#ifdef BG_ABLATE_PUMP_PERMISSION
    // Never shipped: pumpd-noperm (CMakeLists.txt) skips the custom pump:command / pump:status check,
    // leaving the kernel channel rules and the 0660 file mode, to measure what the permission adds.
    const bool skip_perm = true;
#else
    const bool skip_perm = false;
#endif
    if (want_write) {
        if (!skip_perm && secpol_check_permission(&ctp->info, g_self_type, g_perm_command) != 0) {
            log_line(LogLevel::Warning, "refused write open from pid %d: no pump:command permission", ctp->info.pid);
            return EPERM;
        }
        if (g_writers > 0) {
            log_line(LogLevel::Warning, "refused second writer pid %d", ctp->info.pid);
            return EBUSY;
        }
    } else if (!skip_perm && secpol_check_permission(&ctp->info, g_self_type, g_perm_status) != 0) {
        return EPERM;
    }
    const int r = iofunc_open_default(ctp, msg, handle, extra);
    if (r == EOK && want_write) {
        ++g_writers;
        log_line(LogLevel::Info, "supervisor pid %d attached for writing", ctp->info.pid);
    }
    return r;
}

int io_close_ocb(resmgr_context_t* ctp, void* reserved, RESMGR_OCB_T* ocb) {
    if (ocb->ioflag & _IO_FLAG_WR) {
        --g_writers;
        if (g_writers == 0 && g_supervisor_losses < 255) ++g_supervisor_losses;
        log_line(LogLevel::Warning, "writer closed /dev/pump0; dead-man timer still running");
    }
    return iofunc_close_ocb_default(ctp, reserved, ocb);
}

void fill_status(PumpWireStatus& w, const Clock& c) {
    const PumpStatus s = g_pump->status();
    std::memset(&w, 0, sizeof w);
    w.delivered_total_mu = s.delivered_total_mu;
    w.counted_mu = g_pump->counted_mu();
    w.requested_mu = g_pump->requested_mu();
    w.reservoir_mu = g_pump->reservoir_mu();
    w.therapy_ms = c.therapy_ms;
    w.basal_cuh = s.basal_cuh;
    w.bolus_remaining_cu = s.bolus_remaining_cu;
    w.running = s.running;
    w.deadman_tripped = s.deadman_tripped;
    w.writer_attached = g_writers > 0;
    w.supervisor_losses = static_cast<uint8_t>(g_supervisor_losses);
}

int io_devctl(resmgr_context_t* ctp, io_devctl_t* msg, RESMGR_OCB_T* ocb) {
    int status = iofunc_devctl_default(ctp, msg, ocb);
    if (status != _RESMGR_DEFAULT) return status;
    const bool writer = (ocb->ioflag & _IO_FLAG_WR) != 0;
    void* data = _DEVCTL_DATA(msg->i);
    Locked lock;
    const Clock c = g_tb.now();
    int nbytes = 0;
    PumpErr e = PumpErr::Ok;
    switch (msg->i.dcmd) {
        case DCMD_PUMP_STATUS: {
            g_pump->advance(c);
            PumpWireStatus w;
            fill_status(w, c);
            std::memcpy(data, &w, sizeof w);
            nbytes = sizeof w;
            break;
        }
        case DCMD_PUMP_HISTORY: {
            PumpHistory h;
            std::memset(&h, 0, sizeof h);
            h.count = g_pump->history(h.rec, 32);
            std::memcpy(data, &h, sizeof h);
            nbytes = sizeof h;
            break;
        }
        case DCMD_PUMP_SET_BASAL:
        case DCMD_PUMP_BOLUS:
        case DCMD_PUMP_STOP:
        case DCMD_PUMP_KEEPALIVE: {
            if (!writer) return EPERM;  // a read-only open can never move the motor
            int32_t v = 0;
            if (msg->i.dcmd == DCMD_PUMP_SET_BASAL || msg->i.dcmd == DCMD_PUMP_BOLUS) {
                if (msg->i.nbytes < sizeof v) return EINVAL;
                std::memcpy(&v, data, sizeof v);
            }
            if (msg->i.dcmd == DCMD_PUMP_SET_BASAL) e = g_pump->set_basal(v, c);
            else if (msg->i.dcmd == DCMD_PUMP_BOLUS) e = g_pump->bolus(v, c);
            else if (msg->i.dcmd == DCMD_PUMP_STOP) e = g_pump->stop(c);
            else g_pump->keepalive(c);
            if (e != PumpErr::Ok) return static_cast<int>(e);
            break;
        }
        default:
            return ENOSYS;
    }
    std::memset(&msg->o, 0, sizeof msg->o);
    msg->o.ret_val = 0;
    msg->o.nbytes = nbytes;
    return _RESMGR_PTR(ctp, &msg->o, sizeof(msg->o) + nbytes);
}

int io_read(resmgr_context_t* ctp, io_read_t* msg, RESMGR_OCB_T* ocb) {
    int status = iofunc_read_verify(ctp, msg, ocb, nullptr);
    if (status != EOK) return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;
    static char text[640];
    Locked lock;
    const Clock c = g_tb.now();
    g_pump->advance(c);
    const PumpStatus s = g_pump->status();
    const int len = std::snprintf(text, sizeof text,
                                  "motor      %s\nbasal      %d.%02d U/h\nbolus left %d.%02d U\ndelivered  %lld.%03lld U\n"
                                  "reservoir  %lld U\ndead-man   %s\nwriter     %s\n"
                                  "stall trips %d, worst motor-tick gap %lld ms, watchdog worst late %lld ms\n",
                                  s.running ? "enabled" : "stopped", s.basal_cuh / 100, s.basal_cuh % 100,
                                  s.bolus_remaining_cu / 100, s.bolus_remaining_cu % 100,
                                  static_cast<long long>(s.delivered_total_mu / 1000),
                                  static_cast<long long>(s.delivered_total_mu % 1000),
                                  static_cast<long long>(g_pump->reservoir_mu() / 1000),
                                  s.deadman_tripped ? "TRIPPED" : "ok", g_writers ? "bolusguard attached" : "none",
                                  g_stall_trips.load(), static_cast<long long>(g_worst_tick_gap_ms.load()),
                                  static_cast<long long>(g_worst_watchdog_late_ms.load()));
    const off_t off = ocb->offset;
    if (off >= len) {
        _IO_SET_READ_NBYTES(ctp, 0);
        return _RESMGR_NPARTS(0);
    }
    size_t n = static_cast<size_t>(len - off);
    if (n > msg->i.nbytes) n = msg->i.nbytes;
    SETIOV(ctp->iov, text + off, n);
    _IO_SET_READ_NBYTES(ctp, n);
    ocb->offset += n;
    return _RESMGR_NPARTS(1);
}

// 5 ms tick from our own timer: integrate the motor, enforce the dead-man, apply scenario faults.
int on_tick(message_context_t*, int, unsigned, void*) {
    Locked lock;
    const Clock c = g_tb.now();
    const int64_t gap = c.wall_ms - g_last_tick_ms.exchange(c.wall_ms);
    if (gap > g_worst_tick_gap_ms.load()) g_worst_tick_gap_ms = gap;
    g_pump->advance(c);
    const bool tripped = g_pump->status().deadman_tripped;
    if (tripped && !g_was_tripped) {
        trace(TR_PUMP_STOP, 1, 0);
        log_line(LogLevel::Critical, "dead-man: no supervisor refresh for %d ms, motor stopped", g_deadman_ms);
    }
    g_was_tripped = tripped;
    if (g_have_sc) {
        const int32_t wm = g_tb.window_minute(c.therapy_ms);
        while (g_next_action < g_sc.actions.size() && g_sc.actions[g_next_action].minute <= wm) {
            const Action& a = g_sc.actions[g_next_action++];
            if (a.kind == ActKind::PumpReservoir) g_pump->set_reservoir_mu(static_cast<int64_t>(a.value) * 10);
            if (a.kind == ActKind::PumpOverdeliver) {
                g_pump->set_overdelivery_pct(a.value);
                log_line(LogLevel::Warning, "fault injected: motor delivers %d%% of its count", a.value);
            }
        }
    }
    return 0;
}

// The stall watchdog (see the header). Absolute 5 ms period, so its own lateness is measured too.
void* stall_watchdog(void*) {
    struct timespec next;
    clock_gettime(CLOCK_MONOTONIC, &next);
    for (;;) {
        next.tv_nsec += 5 * 1000000L;
        if (next.tv_nsec >= 1000000000L) { next.tv_nsec -= 1000000000L; ++next.tv_sec; }
        while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, nullptr) == EINTR) {}
        const int64_t now = now_wall_ms();
        const int64_t due = static_cast<int64_t>(next.tv_sec) * 1000 + next.tv_nsec / 1000000;
        if (now - due > g_worst_watchdog_late_ms.load()) g_worst_watchdog_late_ms = now - due;
        if (now - due > 50) clock_gettime(CLOCK_MONOTONIC, &next);  // held off too: re-base, no burst
        const int64_t silent = now - g_last_tick_ms.load();
        if (silent <= g_watchdog_ms) continue;
        bool tripped;
        {
            Locked lock;  // priority inheritance: a starved holder runs at our priority until it lets go
            tripped = g_pump->trip(g_tb.now());
            if (tripped) g_was_tripped = true;  // the tick handler must not log it as a dead-man trip
        }
        if (tripped) {
            ++g_stall_trips;
            trace(TR_PUMP_STOP, 2, static_cast<int>(silent));
            log_line(LogLevel::Critical, "stall watchdog: motor tick silent for %lld ms, motor stopped",
                     static_cast<long long>(silent));
        }
    }
    return nullptr;
}

bool start_watchdog(int prio) {
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setinheritsched(&a, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&a, SCHED_FIFO);
    struct sched_param sp;
    std::memset(&sp, 0, sizeof sp);
    sp.sched_priority = prio;
    pthread_attr_setschedparam(&a, &sp);
    pthread_t t;
    const int r = pthread_create(&t, &a, stall_watchdog, nullptr);
    pthread_attr_destroy(&a);
    if (r != EOK) log_line(LogLevel::Critical, "stall watchdog at priority %d not started: %s", prio, std::strerror(r));
    return r == EOK;
}

}  // namespace

int main(int argc, char** argv) {
    const app::Args args = app::parse_args(argc, argv);
    g_tb = app::time_base(args);
    PumpConfig cfg;
    g_deadman_ms = cfg.deadman_ms = static_cast<int32_t>(args.num("deadman-ms", 1000));
    static PumpModel pump(cfg);
    g_pump = &pump;
    pump.reset(g_tb.now());
    if (args.has("scenario")) {
        std::string err;
        g_have_sc = load_scenario(args.str("scenario"), g_sc, err);
        if (!g_have_sc) { std::fprintf(stderr, "pumpd: %s\n", err.c_str()); return 2; }
    }
    log_open("pumpd");
    // Lock pages before /dev/pump0 exists: no writer can start the dead-man clock while this runs.
    if (!lock_memory()) log_line(LogLevel::Warning, "mlockall refused (%s); pages may be swapped out", std::strerror(errno));
    set_fifo_priority(static_cast<int>(args.num("prio", 55)));
    {
        pthread_mutexattr_t ma;
        pthread_mutexattr_init(&ma);
        pthread_mutexattr_setprotocol(&ma, PTHREAD_PRIO_INHERIT);
        pthread_mutex_init(&g_lock, &ma);
        pthread_mutexattr_destroy(&ma);
    }
    g_watchdog_ms = args.num("watchdog-ms", 20);
    g_last_tick_ms = g_tb.now().wall_ms;

    g_perm_command = secpol_get_permission(nullptr, "pump", "command", 0);
    g_perm_status = secpol_get_permission(nullptr, "pump", "status", 0);
    g_self_type = secpol_get_type_id(nullptr, "pumpd_t");
    if (g_self_type == SECPOL_INVALID_TYPE) g_self_type = secpol_type_id();

    // Fixed-priority channel. The resmgr thread keeps pumpd's own priority (--prio, 55) for
    // every message and the motor-tick pulse; with inheritance a low-priority client left it at
    // 10-20 and a uid-1000 FIFO-20 spinner stalled the tick (the stall watchdog tripped).
    const int chid = ChannelCreate(_NTO_CHF_DISCONNECT | _NTO_CHF_UNBLOCK | _NTO_CHF_FIXED_PRIORITY);
    if (chid == -1) { std::perror("ChannelCreate"); return 1; }
    dispatch_t* dpp = dispatch_create_channel(chid, 0);
    if (!dpp) { std::perror("dispatch_create"); return 1; }
    resmgr_attr_t rattr;
    std::memset(&rattr, 0, sizeof rattr);
    rattr.nparts_max = 1;
    rattr.msg_max_size = 2048;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &g_connect, _RESMGR_IO_NFUNCS, &g_io);
    g_connect.open = io_open;
    g_io.devctl = io_devctl;
    g_io.read = io_read;
    g_io.close_ocb = io_close_ocb;
    iofunc_attr_init(&g_attr, S_IFCHR | 0660, nullptr, nullptr);
    // --pump-owner UID:GID: /dev/pump0 owner and group (0660), so a non-root supervisor in that
    // group can open it and a controller outside it cannot (on top of the secpol rule).
    unsigned po_u = 0, po_g = 0;
    if (std::sscanf(args.str("pump-owner", "0:0").c_str(), "%u:%u", &po_u, &po_g) == 2) {
        g_attr.uid = po_u;
        g_attr.gid = po_g;
    }
    // secpol_resmgr_attach() also applies any mount_point ownership rule from the policy.
    if (secpol_resmgr_attach(nullptr, dpp, &rattr, "/dev/pump0", _FTYPE_ANY, 0, &g_connect, &g_io, &g_attr, nullptr) == -1) {
        std::perror("resmgr_attach /dev/pump0");
        return 1;
    }

    const int code = pulse_attach(dpp, MSG_FLAG_ALLOC_PULSE, 0, on_tick, nullptr);
    const int coid = message_connect(dpp, MSG_FLAG_SIDE_CHANNEL);
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, coid, static_cast<int>(args.num("prio", 55)), code, 0);
    timer_t tid;
    timer_create(CLOCK_MONOTONIC, &ev, &tid);
    struct itimerspec its;
    its.it_value.tv_sec = 0;
    its.it_value.tv_nsec = 5 * 1000000L;
    its.it_interval = its.it_value;
    timer_settime(tid, 0, &its, nullptr);

    // Before the type drop: a thread at 100 needs the priority ability.
    const int wd_prio = static_cast<int>(args.num("watchdog-prio", 100));
    if (!args.has("no-watchdog") && !start_watchdog(wd_prio)) return 5;

    // Startup is done; drop to the runtime type.
    if (!app::drop_to_user(args)) { log_line(LogLevel::Critical, "cannot switch to --user %s", args.str("user").c_str()); return 6; }
    drop_privileges();
    log_line(LogLevel::Info, "pumpd running as uid %d", static_cast<int>(getuid()));
    log_line(LogLevel::Info, "/dev/pump0 ready (dead-man %d ms, stall watchdog %s, prio %d, %lld ms)", g_deadman_ms,
             args.has("no-watchdog") ? "OFF" : "on", wd_prio, static_cast<long long>(g_watchdog_ms));

    dispatch_context_t* ctp = dispatch_context_alloc(dpp);
    // Same rule as bolusguard: a receive that keeps failing ends the driver rather than spinning at
    // priority 55. The stall watchdog trips first (the tick stops), so the motor is already stopped.
    int block_errors = 0;
    for (;;) {
        if (!dispatch_block(ctp)) {
            log_line(LogLevel::Critical, "dispatch_block failed: %s", std::strerror(errno));
            if (++block_errors >= 8) return 7;
            continue;
        }
        block_errors = 0;
        dispatch_handler(ctp);
    }
}
