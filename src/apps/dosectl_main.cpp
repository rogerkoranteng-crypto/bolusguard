// dosectl: the dose controller process. Untrusted by design: it replays the recorded therapy,
// takes typed doses, runs a bolus calculator, and carries whatever defect the scenario injects.
// It can only *ask*: every command goes to bolusguard by MsgSend and waits for a verdict.
//
//   dosectl --recording R.csv --profile P.prof [--scenario S.scn] [--t0-file F --speed N --start-min M]
//           [--beat-name NAME] [--user UID:GID] [--run DIR]
#include <algorithm>
#include <cerrno>
#include <ctime>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unistd.h>

#ifdef BG_PLATFORM_QNX
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <signal.h>
#endif

#include "common.h"
#include "controller.h"
#include "ipc.h"
#include "pump_port.h"
#include <fcntl.h>
#include <sys/stat.h>
#include "rt.h"

using namespace bg;
using namespace bg::plat;

namespace {

#ifdef BG_FAULT_HOOKS  // test-only binary dosectl-test; the deployed dosectl has no fault hooks
// dosectl's own state (the S07 crash-loop test counter and the S15 report) lives only in a directory
// this process owns: --state-dir DIR (default: the --run dir). The directory must be owned by our euid
// (checked after the uid drop) and not group/world writable; files are opened relative to it with
// O_NOFOLLOW, created O_EXCL 0600, and a file not owned by us, not regular, multiply linked, too big or
// not a small positive number is treated as ABSENT (logged), never as a crash loop. Nothing a login can
// create anywhere (/tmp, /dev/shmem, a world-writable run dir) is ever read.
std::string g_state_dir;
int g_state_fd = -2;  // -2 not opened yet, -1 untrusted/missing

int state_dir_fd() {
    if (g_state_fd != -2) return g_state_fd;
    g_state_fd = -1;
    const std::string d = g_state_dir.empty() ? std::string(run_dir()) : g_state_dir;
    const int fd = ::open(d.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    struct stat st{};
    if (fd < 0 || ::fstat(fd, &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != ::geteuid() || (st.st_mode & 022) != 0) {
        log_line(LogLevel::Warning, "state dir %s not trusted (owner %u mode %o, euid %u): state files ignored", d.c_str(),
                 static_cast<unsigned>(st.st_uid), static_cast<unsigned>(st.st_mode & 07777), static_cast<unsigned>(::geteuid()));
        if (fd >= 0) ::close(fd);
        return -1;
    }
    g_state_fd = fd;
    return fd;
}

// Opens NAME in the state dir; the result is trusted (owned by us, regular, one link, not g/o writable).
int open_state(const char* name, int flags) {
    const int dfd = state_dir_fd();
    if (dfd < 0) return -1;
    const int fd = ::openat(dfd, name, flags | O_NOFOLLOW, 0600);
    if (fd < 0) return -1;
    struct stat st{};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != ::geteuid() || st.st_nlink != 1 ||
        (st.st_mode & 022) != 0 || st.st_size > 64) {
        log_line(LogLevel::Warning, "state file %s not trusted (owner %u mode %o links %u): ignored", name,
                 static_cast<unsigned>(st.st_uid), static_cast<unsigned>(st.st_mode & 07777), static_cast<unsigned>(st.st_nlink));
        ::close(fd);
        return -1;
    }
    return fd;
}

// The crash-loop counter: 1..1000 restarts, anything else is "absent".
int read_crash_counter() {
    const int fd = open_state("dosectl.crashloop", O_RDONLY);
    if (fd < 0) return 0;
    char b[16] = {};
    const ssize_t n = ::read(fd, b, sizeof b - 1);
    ::close(fd);
    int v = 0, i = 0;
    for (; i < n && b[i] >= '0' && b[i] <= '9' && i < 5; ++i) v = v * 10 + (b[i] - '0');
    const bool ok = i > 0 && (i == n || (b[i] == '\n' && i + 1 == n)) && v >= 1 && v <= 1000;
    if (!ok) { log_line(LogLevel::Warning, "crash-loop state malformed: ignored"); return 0; }
    return v;
}

void write_crash_counter(int v) {
    const int dfd = state_dir_fd();
    if (dfd < 0) return;
    ::unlinkat(dfd, "dosectl.crashloop", 0);  // only we can write this directory
    if (v <= 0) return;
    const int fd = ::openat(dfd, "dosectl.crashloop", O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (fd < 0) return;
    char b[16];
    const int n = std::snprintf(b, sizeof b, "%d\n", v);
    if (::write(fd, b, static_cast<size_t>(n)) != n) log_line(LogLevel::Warning, "crash-loop state: short write");
    ::close(fd);
}

void report(const char* fmt, int a, int b, int c) {
    const int fd = open_state("dosectl.report", O_WRONLY | O_CREAT | O_APPEND);
    if (fd < 0) { log_line(LogLevel::Warning, "cannot write dosectl.report: %s", std::strerror(errno)); return; }
    char buf[128];
    const int n = std::snprintf(buf, sizeof buf, fmt, a, b, c);
    if (n > 0 && ::write(fd, buf, static_cast<size_t>(n)) != n) log_line(LogLevel::Warning, "dosectl.report: short write");
    ::close(fd);
}

// Scenario S15: the controller goes around bolusguard and tries the motor itself.
void try_direct_pump_write() {
    int err = 0;
    auto p = PumpPort::open("/dev/pump0", true, &err);
    if (!p) {
        log_line(LogLevel::Warning, "direct pump write refused at open: %s", std::strerror(err));
        report("pump_write attempted=%d denied=%d errno=%d\n", 1, 1, err);
        return;
    }
    const int r = p->bolus(500);
    log_line(LogLevel::Critical, "direct pump write: open allowed, bolus returned %d", r);
    report("pump_write attempted=%d denied=%d errno=%d\n", 1, r != 0 ? 1 : 0, -r);
}

#endif  // BG_FAULT_HOOKS

// Latency bench: N bolus commands the supervisor must refuse (above the single-bolus limit, so
// the pump is never touched), timed from MsgSend() to the reply. Prints one JSON object.
int bench(const app::Args& args) {
    const int n = static_cast<int>(args.num("bench", 10000));
    const int gap_us = static_cast<int>(args.num("gap-us", 500));
    auto link = Client::open("bolusguard");
    if (!link) { std::fprintf(stderr, "dosectl: bolusguard not running\n"); return 1; }
    const uint32_t session = static_cast<uint32_t>(getpid()) ^ 0xbe0c0000u;
    uint32_t seq = 0;
    HelloMsg h{};
    h.session = session;
    h.pid = static_cast<uint32_t>(getpid());
    h.started_wall_ms = now_wall_ms();
    seal(h.h, MT_HELLO, ++seq, sizeof h);
    SimpleReply sr{};
    if (link->send(&h, sizeof h, &sr, sizeof sr) < 0) return 1;
    std::vector<uint64_t> ns;
    ns.reserve(static_cast<size_t>(n));
    int vetoed = 0;
    for (int i = 0; i < n; ++i) {
        if (i % 20 == 0) {
            HeartbeatMsg hb{};
            hb.session = session;
            hb.sent_wall_ms = now_wall_ms();
            seal(hb.h, MT_HEARTBEAT, ++seq, sizeof hb);
            link->send(&hb, sizeof hb, &sr, sizeof sr);
        }
        CommandMsg m{};
        m.issued_wall_ms = now_wall_ms();
        m.bg_time_ms = -1;
        m.session = session;
        m.kind = static_cast<uint8_t>(CmdKind::Bolus);
        m.source = static_cast<uint8_t>(BolusSource::Manual);
        m.amount_cu = 2500;
        m.carbs_g = -1;
        m.bg_mgdl = -1;
        m.declared_iob_cu = -1;
        seal(m.h, MT_COMMAND, ++seq, sizeof m);
        VerdictReply v{};
        const uint64_t t0 = now_cycles();
        const int r = link->send(&m, sizeof m, &v, sizeof v);
        const uint64_t t1 = now_cycles();
        if (r < 0) { std::fprintf(stderr, "dosectl: send failed %d\n", r); return 1; }
        ns.push_back(cycles_to_ns(t1 - t0));
        vetoed += v.verdict == static_cast<uint16_t>(Verdict::Veto);
        if (gap_us > 0) {
            struct timespec ts{0, gap_us * 1000L};
            nanosleep(&ts, nullptr);
        }
    }
    std::sort(ns.begin(), ns.end());
    auto pct = [&](double p) { return ns[std::min(ns.size() - 1, static_cast<size_t>(p * static_cast<double>(ns.size())))] / 1000.0; };
    std::printf("{\"commands\": %d, \"vetoed\": %d, \"rtt_us\": {\"p50\": %.1f, \"p99\": %.1f, \"p999\": %.1f, \"max\": %.1f}}\n",
                n, vetoed, pct(0.5), pct(0.99), pct(0.999), ns.back() / 1000.0);
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    const app::Args args = app::parse_args(argc, argv);
    if (args.has("run")) set_run_dir(args.str("run").c_str());
    const int64_t start_mono = now_wall_ms();  // CLOCK_MONOTONIC ms, the same clock bgwatch prints
    const app::TimeBase tb = app::time_base(args);
    const int64_t clock_mono = now_wall_ms();
    log_open("dosectl");
    // Restart timing, comparable with bgwatch's "SIGKILL" line (same monotonic ms)
    std::printf("dosectl: pid %d start mono %lld ms, shared clock read in %lld ms\n", static_cast<int>(getpid()),
                static_cast<long long>(start_mono), static_cast<long long>(clock_mono - start_mono));
    std::fflush(stdout);
    bool first_verdict = true;
#ifndef BG_FAULT_HOOKS
    bool fault_logged = false;
#endif
    if (args.has("bench")) return bench(args);

    Scenario sc;
    Recording rec;
    std::string err;
    // Without --scenario (the product configuration) the controller follows the recorded therapy from
    // minute 0 with no injected fault; a scenario file adds the fault and the window.
    const bool sc_ok = args.has("scenario") ? load_scenario(args.str("scenario"), sc, err) : true;
    if (!sc_ok || !load_recording(args.str("recording"), rec, err)) {
        std::fprintf(stderr, "dosectl: %s\n", err.c_str());
        return 2;
    }
    if (!args.has("scenario")) {
        sc.name = "recorded-therapy";
        sc.start_min = 0;
        sc.length_min = rec.rows.empty() ? 0 : rec.rows.back().minute;
    }
    Policy prof_pol;
    if (args.has("profile")) {
        const PolicyLoad pl = load_policy_file(args.str("profile"), prof_pol);
        if (!pl.ok) { std::fprintf(stderr, "dosectl: profile: %s\n", pl.error.c_str()); return 2; }
    }
    ControllerProfile prof;
    prof.isf_mgdl_per_u = prof_pol.isf_mgdl_per_u;
    prof.icr_g_per_u = prof_pol.icr_g_per_u;
    prof.target_mgdl = prof_pol.target_mgdl;
    prof.dia_min = prof_pol.dia_min;
    prof.peak_min = prof_pol.peak_min;
    prof.heartbeat_ms = static_cast<int32_t>(args.num("heartbeat-ms", 250));

    const uint32_t session = static_cast<uint32_t>(getpid()) * 2654435761u ^ static_cast<uint32_t>(now_wall_ms());
    Controller ctl(sc, rec, prof, session, static_cast<uint32_t>(getpid()));


    // The controller is on the delivery path (its heartbeat keeps delivery trusted), so it runs
    // above the procnto -P 21 user cap, below cgmfeed (40), bolusguard (50) and pumpd (55).
    set_fifo_priority(static_cast<int>(args.num("prio", 30)));
    if (!app::drop_to_user(args)) { std::fprintf(stderr, "dosectl: cannot switch to --user\n"); return 6; }

#ifdef BG_FAULT_HOOKS
    // Crash-loop fault (S07): die again shortly after each restart while the counter lasts. Read only
    // after the uid drop, from the trusted state dir (see open_state).
    if (args.has("state-dir")) {
        g_state_dir = args.str("state-dir");
        (void)::mkdir(g_state_dir.c_str(), 0700);  // as the dropped uid; an existing dir is then checked as usual
    }
    int crash_left = read_crash_counter();
    int64_t crash_at = -1;
    if (crash_left > 0) {
        write_crash_counter(crash_left - 1);
        crash_at = now_wall_ms() + 30;
    }
#endif

    // --beat-name N: a MsgSend beat about every 100 ms to bgwatch's channel /dev/name/local/N.
    // No file: bgwatch reads the sender's pid/uid from the kernel and the policy lets only dosectl_t
    // connect to it. Each send is bounded (50 ms) so a stopped bgwatch can never block the controller.
#ifdef BG_PLATFORM_QNX
    struct BeatMsg { uint16_t type; uint16_t sub; int32_t pid_claim; int64_t seq; };
    const std::string beat_name = args.has("beat-name") ? args.str("beat-name") : std::string();
    int beat_coid = -1;
    int64_t beat_seq = 0, beat_at = 0;
    int beat_errno_logged = 0;
#endif
    std::unique_ptr<Client> link;
    bool begun = false;
    std::vector<OutMsg> out;
    std::vector<Action> proc;
    for (;;) {
#ifdef BG_PLATFORM_QNX
        if (!beat_name.empty() && now_wall_ms() >= beat_at) {
            beat_at = now_wall_ms() + 100;
            if (beat_coid < 0) beat_coid = name_open(beat_name.c_str(), 0);
            int berr = beat_coid < 0 ? errno : 0;
            if (beat_coid >= 0) {
                BeatMsg bm{0x4247, 0, static_cast<int32_t>(getpid()), ++beat_seq};
                uint64_t to = 50000000ULL;
                TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, nullptr, &to, nullptr);
                if (MsgSend(beat_coid, &bm, sizeof bm, nullptr, 0) == -1) {
                    berr = errno;
                    if (berr != ETIMEDOUT) { name_close(beat_coid); beat_coid = -1; }
                }
            }
            if (berr && berr != beat_errno_logged)
                log_line(LogLevel::Warning, "beat to %s: %s", beat_name.c_str(), std::strerror(berr));
            beat_errno_logged = berr;
        }
#endif
        if (!link) {
            link = Client::open("bolusguard");
            if (!link) { app::sleep_ms(20); continue; }
            if (begun) ctl.set_session(ctl.session() * 2654435761u + 0x9e3779b9u);  // a reconnect is a new session
            ctl.begin(tb.now().therapy_ms, now_wall_ms());  // new HELLO on every (re)connect
            begun = true;
        }
#ifdef BG_FAULT_HOOKS
        if (crash_at >= 0 && now_wall_ms() >= crash_at) {
            log_line(LogLevel::Critical, "crash-loop fault: aborting (%d more)", crash_left - 1);
            std::abort();
        }
#endif
        const Clock c = tb.now();
        out.clear();
        proc.clear();
        ctl.step(c.therapy_ms, c.wall_ms, out, proc);
        for (const OutMsg& m : out) {
            alignas(8) unsigned char reply[sizeof(VerdictReply)];
            const int n = link->send(m.bytes.data(), m.len, reply, sizeof reply);
            if (n < 0) {
                log_line(LogLevel::Warning, "bolusguard unreachable (%s); reconnecting", std::strerror(-n));
                link.reset();
                break;
            }
            if (m.type == MT_COMMAND && n == static_cast<int>(sizeof(VerdictReply))) {
                VerdictReply v;
                std::memcpy(&v, reply, sizeof v);
                ctl.on_verdict(v, c.therapy_ms);
                if (first_verdict) {
                    first_verdict = false;
                    std::printf("dosectl: pid %d first verdict at mono %lld ms (%lld ms after start): #%u %s\n",
                                static_cast<int>(getpid()), static_cast<long long>(now_wall_ms()),
                                static_cast<long long>(now_wall_ms() - start_mono), v.seq, v.text);
                    std::fflush(stdout);
                }
                log_line(v.verdict == static_cast<uint16_t>(Verdict::Accept) ? LogLevel::Info : LogLevel::Warning,
                         "#%u %s", v.seq, v.text);
            }
        }
#ifdef BG_FAULT_HOOKS
        for (const Action& a : proc) {
            switch (a.kind) {
                case ActKind::Crash:
                    log_line(LogLevel::Critical, "crash fault: aborting");
                    std::abort();
                case ActKind::CrashLoop:
                    write_crash_counter(a.value);
                    log_line(LogLevel::Critical, "crash-loop fault: aborting, %d restarts will also crash", a.value);
                    std::abort();
                case ActKind::DirectPumpWrite:
                    try_direct_pump_write();
                    break;
                default: break;
            }
        }
        if (ctl.hung()) {
            log_line(LogLevel::Critical, "hang fault: controller stops responding");
            for (;;) pause();
        }
#else
        // Deployment build: scenario fault actions (crash, crash loop, direct pump write, hang) are not
        // compiled in. They are logged once and ignored.
        if (!proc.empty() && !fault_logged) {
            fault_logged = true;
            log_line(LogLevel::Warning, "scenario fault action ignored: fault hooks are compiled out of this build");
        }
#endif
        (void)begun;
        app::sleep_ms(10);
    }
}
