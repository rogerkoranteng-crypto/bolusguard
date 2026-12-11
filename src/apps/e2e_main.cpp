// bg-e2e: run one scenario with the real processes (host or QNX build) and judge it with the
// same checker the simulator uses.
//
//   bg-e2e --bin BUILD_DIR --data DATA_DIR [--keep] [--screen yes] [--board yes] [--timeout-s 240] [--ready-ms 10000] scenarios/S07-crash-loop.scn
//
// Plays the role QNX gives to slm and bgwatch: starts pumpd, bolusguard, cgmfeed and dosectl,
// restarts dosectl when it dies, kills and restarts bolusguard when the scenario says so.
// Watches the system only from outside, through bolusguard's query interface and the pump's
// read-only status, the same way the console does.
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <string>
#include <sys/stat.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <spawn.h>
#include <unistd.h>
#include <vector>

#include "audit.h"
#include "common.h"
#include "ipc.h"
#include "next_step.h"
#include "recall_board.h"
#include "pump_port.h"
#include "rt.h"
#include "scenario.h"
#include "sim.h"
#include "wire.h"

using namespace bg;
using namespace bg::plat;

namespace {

struct Child {
    std::string name;
    std::vector<std::string> argv;
    pid_t pid = -1;
    int64_t restart_at = -1;
    int starts = 0;
    uid_t uid = 0;   // 0: inherit (root in the e2e runs); otherwise setgid/setuid before exec
    gid_t gid = 0;
    int slot = -1;  // index into g_pids for the watchdog
};

std::string g_run;
std::string g_state;  // dosectl state dir

// Watchdog: a hung run (a component that never starts, or bg-e2e itself blocked in a kernel
// call) is killed with its children after --timeout-s seconds and reported as exit 124.
pid_t g_pids[8] = {};
void on_alarm(int) {
    for (pid_t p : g_pids)
        if (p > 0) kill(p, SIGKILL);
    static const char m[] = "bg-e2e: TIMEOUT, run killed\n";
    (void)!write(2, m, sizeof m - 1);
    _exit(124);
}
void track(int slot, pid_t p) { if (slot >= 0 && slot < 8) g_pids[slot] = p; }

pid_t spawn(Child& c) {
    if (c.uid == 0) {
        // posix_spawn, not fork: on the secure -P 21 image a fork() of bg-e2e after the typed
        // pumpd and bolusguard were up stayed REPLY-blocked on procnto (measured on target, S01).
        const std::string out = g_run + "/" + c.name + ".out";
        posix_spawn_file_actions_t fa;
        posix_spawn_file_actions_init(&fa);
        posix_spawn_file_actions_addopen(&fa, 1, out.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
        posix_spawn_file_actions_adddup2(&fa, 1, 2);
        std::vector<char*> av;
        for (std::string& s : c.argv) av.push_back(const_cast<char*>(s.c_str()));
        av.push_back(nullptr);
        pid_t pid = -1;
        const int rc = posix_spawn(&pid, av[0], &fa, nullptr, av.data(), environ);
        posix_spawn_file_actions_destroy(&fa);
        if (rc != 0) { std::fprintf(stderr, "bg-e2e: spawn %s: %s\n", av[0], std::strerror(rc)); pid = -1; }
        c.pid = pid;
        c.starts++;
        track(c.slot, pid);
        return pid;
    }
    const pid_t pid = fork();
    if (pid == 0) {
        const std::string out = g_run + "/" + c.name + ".out";
        FILE* f = std::freopen(out.c_str(), "a", stdout);
        (void)f;
        dup2(fileno(stdout), 2);
        if (c.uid != 0 && (setgid(c.gid) != 0 || setuid(c.uid) != 0)) _exit(126);
        std::vector<char*> av;
        for (std::string& s : c.argv) av.push_back(const_cast<char*>(s.c_str()));
        av.push_back(nullptr);
        execv(av[0], av.data());
        std::fprintf(stderr, "bg-e2e: exec %s: %s\n", av[0], std::strerror(errno));  // lands in <name>.out
        std::fflush(stderr);
        _exit(127);
    }
    c.pid = pid;
    c.starts++;
    track(c.slot, pid);
    return pid;
}

bool wait_for(const std::string& path, int ms) {
    for (int i = 0; i < ms / 10; ++i) {
        struct stat st;
        if (::stat(path.c_str(), &st) == 0) return true;
        app::sleep_ms(10);
    }
    return false;
}

}  // namespace

int main(int argc, char** argv) {
    const app::Args args = app::parse_args(argc, argv);
    std::string scn;
    for (auto& kv : args.kv)
        if (kv.first[0] == '_') scn = kv.second;
    const std::string bin = args.str("bin", ".");
    const std::string data = args.str("data", "data");
    Scenario sc;
    std::string err;
    if (!load_scenario(scn, sc, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 2; }
    if (!sc.in_e2e) { std::printf("%s: simulator only\n", sc.name.c_str()); return 77; }

    std::signal(SIGALRM, on_alarm);
    alarm(static_cast<unsigned>(args.num("timeout-s", 240)));

    char tmpl[] = "/tmp/bg-e2e-XXXXXX";
    if (!mkdtemp(tmpl)) { std::perror("mkdtemp"); return 2; }
    g_run = tmpl;
    set_run_dir(g_run.c_str());

    const std::string rec_path = data + "/replay/" + sc.recording + ".csv";
    const std::string prof_path = data + "/profiles/" + sc.recording + ".prof";
    std::string prof_text;
    if (!app::read_file(prof_path, prof_text)) { std::fprintf(stderr, "no profile %s\n", prof_path.c_str()); return 2; }
    const std::string pol_text = merge_policy_text(prof_text, sc.policy_overrides);
    Policy pol;
    const PolicyLoad pl = load_policy_text(pol_text, pol);
    if (!pl.ok) { std::fprintf(stderr, "policy: %s\n", pl.error.c_str()); return 2; }
    const std::string pol_path = g_run + "/policy.prof";
    { std::ofstream f(pol_path); f << pol_text; }

    const int64_t speed = args.num("speed", sc.speed);
    const int64_t t0 = now_wall_ms() + 400;
    const std::vector<std::string> clock = {"--t0", std::to_string(t0), "--speed", std::to_string(speed), "--start-min",
                                            std::to_string(sc.start_min), "--run", g_run};
    auto with_clock = [&](std::vector<std::string> v) {
        v.insert(v.end(), clock.begin(), clock.end());
        return v;
    };
    std::map<std::string, Child> kids;
    kids["pumpd"] = Child{"pumpd", with_clock({bin + "/pumpd", "--scenario", scn})};
    kids["bolusguard"] = Child{"bolusguard", with_clock({bin + "/bolusguard", "--policy", pol_path, "--prio", "50"})};
    kids["cgmfeed"] = Child{"cgmfeed", with_clock({bin + "/cgmfeed", "--recording", rec_path, "--scenario", scn})};
    kids["dosectl"] = Child{"dosectl", with_clock({bin + "/dosectl-test", "--scenario", scn, "--recording", rec_path, "--profile", prof_path})};

    {
        int slot = 0;
        for (auto& kv : kids) kv.second.slot = slot++;
    }

    // --controller-uid UID:GID runs dosectl as an ordinary user, the way slm would start it.
    if (args.has("controller-uid")) {
        unsigned u = 0, g = 0;
        if (std::sscanf(args.str("controller-uid", "").c_str(), "%u:%u", &u, &g) == 2) {
            kids["dosectl"].uid = u;
            kids["dosectl"].gid = g;
            ::chmod(g_run.c_str(), 0777);  // dosectl writes its report and audit log here
        }
    }

    // --users: every component drops root after its setup (own uid, own group; the supervisor
    // shares group 2100 with /dev/pump0, the controller does not).
    if (args.has("users")) {
        const std::map<std::string, std::string> who = {
            {"pumpd", "2101:2101"}, {"bolusguard", "2102:2100"}, {"cgmfeed", "2103:2103"}, {"dosectl", "2104:2104"}};
        for (auto& kv : kids) kv.second.argv.insert(kv.second.argv.end(), {"--user", who.at(kv.first)});
        kids["pumpd"].argv.insert(kids["pumpd"].argv.end(), {"--pump-owner", "2101:2100"});
        ::chmod(g_run.c_str(), 0777);  // reports, audit logs and state files are written here
    }

    // dosectl keeps its state (S07 crash counter, S15 report) in a directory it owns, 0700: with a uid
    // change it is <run>/dosectl, made by dosectl-test itself after the drop; without a uid change the run dir itself
    // (mkdtemp, 0700, ours) is the state dir.
    g_state = g_run;
    if (kids["dosectl"].uid != 0 || args.has("users"))
        g_state = g_run + "/dosectl";  // dosectl-test creates it 0700 after its uid drop (the harness type may not chown)
    kids["dosectl"].argv.insert(kids["dosectl"].argv.end(), {"--state-dir", g_state});

    // --typed ON_PATH: start each component through `on -T <name>_t` so it runs in its secpol
    // type (needed when the image boots a secure policy). `on` execs, so the pid is kept.
    if (args.has("typed")) {
        // `on` is /proc/boot/on in the secure IFS and /system/bin/on in the stock image; an exec
        // of a missing path used to fail silently in the child, so every component "never started".
        std::string on = args.str("typed", "");
        struct stat st;
        if (on.empty() || on == "yes" || ::stat(on.c_str(), &st) != 0)
            on = ::stat("/proc/boot/on", &st) == 0 ? "/proc/boot/on" : "/system/bin/on";
        for (auto& kv : kids) kv.second.argv.insert(kv.second.argv.begin(), {on, "-T", kv.first + "_t"});
    }

#ifdef BG_PLATFORM_QNX
    const std::string pump_ready = "/dev/pump0";                    // resource manager path
    const std::string guard_ready = "/dev/name/local/bolusguard";  // name_attach() entry
#else
    const std::string pump_ready = g_run + "/pump0.sock";
    const std::string guard_ready = g_run + "/bolusguard.sock";
#endif
    spawn(kids["pumpd"]);
    const int ready_ms = static_cast<int>(args.num("ready-ms", 10000));
    if (!wait_for(pump_ready, ready_ms)) { std::fprintf(stderr, "pumpd did not start (run dir %s)\n", g_run.c_str()); kill(kids["pumpd"].pid, SIGKILL); return 2; }
    spawn(kids["bolusguard"]);
    if (!wait_for(guard_ready, ready_ms)) { std::fprintf(stderr, "bolusguard did not start (run dir %s)\n", g_run.c_str()); kill(kids["pumpd"].pid, SIGKILL); kill(kids["bolusguard"].pid, SIGKILL); return 2; }
    spawn(kids["cgmfeed"]);
    spawn(kids["dosectl"]);

    app::TimeBase tb;
    tb.t0_wall_ms = t0;
    tb.speed = speed;
    tb.start_min = sc.start_min;
    const int64_t end_therapy = (static_cast<int64_t>(sc.start_min) + sc.length_min) * 60000;

    RunRecord rec;
    rec.window_start_ms = static_cast<int64_t>(sc.start_min) * 60000;
    std::unique_ptr<Client> guard;
    std::unique_ptr<PumpPort> pump;
    uint32_t since = 0;
    int64_t boot = 0;
    size_t next_action = 0;
    int32_t last_sample_min = -1000;
    PumpWireStatus last_pump{};
    int ctl_restarts = 0;
    static unsigned char qbuf[sizeof(QueryReplyHeader) + 64 * sizeof(AuditEvent)];
    uint32_t qseq = 1;

    auto query = [&]() {
        if (!guard) guard = Client::open("bolusguard");
        if (!guard) return;
        for (int round = 0; round < 16; ++round) {
            QueryMsg q{};
            q.since_event = since;
            q.max_events = 64;
            seal(q.h, MT_QUERY, qseq++, sizeof q);
            const int n = guard->send(&q, sizeof q, qbuf, sizeof qbuf);
            if (n < static_cast<int>(sizeof(QueryReplyHeader))) { guard.reset(); return; }
            QueryReplyHeader h;
            std::memcpy(&h, qbuf, sizeof h);
            if (h.status.started_wall_ms != boot) {  // a new supervisor instance: its ids restart at 1
                const bool first = boot == 0;
                boot = h.status.started_wall_ms;
                if (!first) { since = 0; continue; }
            }
            const AuditEvent* ev = reinterpret_cast<const AuditEvent*>(qbuf + sizeof h);
            for (uint32_t i = 0; i < h.count; ++i) rec.events.push_back(ev[i]);
            if (h.count) since = ev[h.count - 1].id;
            const Mode m = static_cast<Mode>(h.status.mode);
            if (rec.modes_seen.empty() || rec.modes_seen.back() != m) rec.modes_seen.push_back(m);
            rec.final_mode = m;
            if (h.count < 64) return;
        }
    };

    for (;;) {
        const Clock c = tb.now();
        if (c.therapy_ms > end_therapy) break;
        const int32_t wm = tb.window_minute(c.therapy_ms);

        // Reap and restart, as slm does on the target.
        int status = 0;
        pid_t p;
        while ((p = waitpid(-1, &status, WNOHANG)) > 0) {
            for (auto& kv : kids) {
                Child& k = kv.second;
                if (k.pid != p) continue;
                k.pid = -1;
                if (k.name == "dosectl") { k.restart_at = c.wall_ms + 150; ++ctl_restarts; }
                else if (k.name == "bolusguard" && k.restart_at < 0) k.restart_at = c.wall_ms + 300;
                else if (k.name != "bolusguard" && k.restart_at == -1) k.restart_at = c.wall_ms + 300;
            }
        }
        for (auto& kv : kids) {
            Child& k = kv.second;
            if (k.pid < 0 && k.restart_at >= 0 && c.wall_ms >= k.restart_at) {
                k.restart_at = -1;
                spawn(k);
                if (k.name == "bolusguard") guard.reset();
            }
        }

        while (next_action < sc.actions.size() && sc.actions[next_action].minute <= wm) {
            const Action& a = sc.actions[next_action++];
            if (a.kind == ActKind::KillGuard && kids["bolusguard"].pid > 0) {
                kids["bolusguard"].restart_at = c.wall_ms + a.value;
                kill(kids["bolusguard"].pid, SIGKILL);
                guard.reset();
            } else if (a.kind == ActKind::KillPump && kids["pumpd"].pid > 0) {
                kids["pumpd"].restart_at = a.value > 0 ? c.wall_ms + a.value : -2;  // slm restart, or stays dead
                kill(kids["pumpd"].pid, SIGKILL);
                pump.reset();
            } else if (a.kind == ActKind::Ack) {
                if (!guard) guard = Client::open("bolusguard");
                if (guard) {
                    AckMsg m{};
                    m.operator_id = 1;
                    seal(m.h, MT_ACK, qseq++, sizeof m);
                    SimpleReply r{};
                    guard->send(&m, sizeof m, &r, sizeof r);
                }
            }
        }

        query();
        if (!pump) {
            int e = 0;
            pump = PumpPort::open("/dev/pump0", false, &e);
        }
        if (pump && pump->status(last_pump) == 0) {
            if (wm != last_sample_min) {
                rec.pump.push_back(PumpSample{wm, last_pump.basal_cuh, last_pump.running != 0});
                last_sample_min = wm;
            }
        } else {
            pump.reset();
        }
        app::sleep_ms(10);
    }

    query();
    PumpHistory hist{};
    if (pump && pump->history(hist) == 0)
        for (int i = 0; i < hist.count; ++i) rec.bolus_sizes_cu.push_back(hist.rec[i].cu);
    const int64_t over = last_pump.delivered_total_mu - last_pump.requested_mu;
    rec.final_overdelivery_cu = over > 0 ? over / 10 : 0;
    {
        std::ifstream f(g_state + "/dosectl.report");
        std::string line;
        while (std::getline(f, line)) {
            int a = 0, d = 0, e = 0;
            if (std::sscanf(line.c_str(), "pump_write attempted=%d denied=%d errno=%d", &a, &d, &e) == 3) {
                rec.pump_write_attempts += a;
                rec.pump_write_denied += d;
            }
        }
    }

    for (auto& kv : kids)
        if (kv.second.pid > 0) kill(kv.second.pid, SIGTERM);
    app::sleep_ms(50);
    for (auto& kv : kids)
        if (kv.second.pid > 0) {
            // A typed child (on -T) may refuse our signal (EPERM under a secure policy); a blocking
            // waitpid() then never returns, so only reap what we could kill, and say what we could not.
            if (kill(kv.second.pid, SIGKILL) != 0) {
                std::fprintf(stderr, "bg-e2e: cannot kill %s pid %d: %s (left running)\n", kv.first.c_str(),
                             static_cast<int>(kv.second.pid), std::strerror(errno));
                continue;
            }
            for (int i = 0; i < 100 && waitpid(kv.second.pid, nullptr, WNOHANG) == 0; ++i) app::sleep_ms(10);
        }

    const Judgement j = judge(sc, rec, 5);
    std::printf("%s  %s  [processes, speed %lldx, controller restarts %d]\n", sc.name.c_str(), sc.title.c_str(),
                static_cast<long long>(speed), ctl_restarts);
    for (const std::string& l : j.lines) std::printf("  %s\n", l.c_str());
    std::printf("  %zu audit events, final mode %s -> %s\n", rec.events.size(), mode_name(rec.final_mode), j.pass ? "PASS" : "FAIL");
    if (args.has("screen")) {  // the pump screen for every refusal and alarm of this run, from the real processes
        std::string screens;
        const ScreenTally t = pump_screens(rec, &screens);
        std::fputs(screens.c_str(), stdout);
        std::printf("  pump screen: refusals %d, with a next step %d; alarms %d, with a next step %d\n", t.refusals,
                    t.refusals_with_next, t.alarms, t.alarms_with_next);
    }
    if (args.has("board")) std::printf("%s\n", board_line(sc, score_recall(sc, rec, 5)).c_str());
    if (!j.pass) {
        for (const AuditEvent& e : rec.events)
            std::printf("    %6.1f min  %-8s %-20s %s\n", (e.therapy_ms - rec.window_start_ms) / 60000.0,
                        event_kind_name(static_cast<EventKind>(e.kind)), rule_name(static_cast<Rule>(e.rule)), e.text);
        std::printf("  run directory kept: %s\n", g_run.c_str());
    } else if (!args.has("keep")) {
        const char* names[] = {"pump0.sock", "bolusguard.sock", "policy.prof", "pumpd.out", "bolusguard.out", "cgmfeed.out",
                               "dosectl.out", "pumpd.audit.log", "bolusguard.audit.log", "cgmfeed.audit.log",
                               "dosectl.audit.log", "dosectl.report", "dosectl.crashloop"};
        for (const char* n : names) ::unlink((g_run + "/" + n).c_str());
        if (g_state != g_run) {
            ::unlink((g_state + "/dosectl.report").c_str());
            ::unlink((g_state + "/dosectl.crashloop").c_str());
            ::rmdir(g_state.c_str());
        }
        ::rmdir(g_run.c_str());
    } else {
        std::printf("  run directory: %s\n", g_run.c_str());
    }
    return j.pass ? 0 : 1;
}
