// bgwatch: resident watchdog for the dose controller (QNX only).
//
// bgwatch owns a channel, name_attach'ed as --name (default "bg-watch", /dev/name/local/bg-watch),
// created with _NTO_CHF_FIXED_PRIORITY before the root drop so its one thread keeps FIFO --prio for
// every message and pulse. dosectl --beat-name sends a small MsgSend beat about every 100 ms. For each
// beat bgwatch takes the sender's pid and uid from the kernel (MsgInfo + ConnectClientInfo), never from
// the message, and counts it only when that pid is the verified controller: exactly one process whose
// executable is --exe, whose real and effective uid are --uid and whose secpol type is --type
// (devctl DCMD_PROC_INFO). The policy lets only dosectl_t connect to bgwatch_t at all.
//
// A periodic timer pulse on the same channel (every --period-ms) is the check: a period with no
// counted beat is a miss, and after --misses misses bgwatch re-verifies the pid and SIGKILLs it; slm
// restarts the controller. A refused beat is logged and changes nothing: it cannot cause a kill and
// cannot stand in for a missing real beat. No polling, no sleeps: the thread is either handling a
// beat or a check, or RECEIVE-blocked.
//
// Runs as type bgwatch_t, SCHED_FIFO --prio, mlockall; --user UID:GID drops root after setup.
#include <dirent.h>
#include <sys/dispatch.h>
#include <sys/iomsg.h>
#include <sys/neutrino.h>
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/procfs.h>
#include <sys/stat.h>
#include <devctl.h>
#include <secpol/secpol.h>
#include <time.h>
#include <unistd.h>

static long long now_ms() {
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

static bool g_debug = false;

struct Want {
    const char* exe;
    uid_t uid;
    uint32_t type;  // SECPOL_INVALID_TYPE when no policy is loaded
};

// true when pid is the controller: exe path, uid/euid and secpol type all match.
static bool is_controller(int pid, const Want& w) {
    char p[64];
    snprintf(p, sizeof p, "/proc/%d/exefile", pid);
    int fd = open(p, O_RDONLY);
    if (fd < 0) { if (g_debug && pid > 1300000) printf("bgwatch: pid %d exefile: %s\n", pid, strerror(errno)); return false; }
    char exe[256] = {};
    const ssize_t n = read(fd, exe, sizeof exe - 1);
    close(fd);
    if (n <= 0) return false;
    for (ssize_t k = n - 1; k >= 0 && (exe[k] == '\n' || exe[k] == ' ' || exe[k] == 0); --k) exe[k] = 0;
    if (g_debug && strstr(exe, "dosectl")) printf("bgwatch: pid %d exe '%s'\n", pid, exe);
    if (strcmp(exe, w.exe) != 0) return false;
    snprintf(p, sizeof p, "/proc/%d/ctl", pid);
    fd = open(p, O_RDONLY);
    if (fd < 0) { if (g_debug) printf("bgwatch: pid %d open %s: %s\n", pid, p, strerror(errno)); return false; }
    procfs_info info{};
    const int r = devctl(fd, DCMD_PROC_INFO, &info, sizeof info, nullptr);
    close(fd);
    if (g_debug) printf("bgwatch: pid %d info r=%d uid %u euid %u type %u (want %u)\n", pid, r, (unsigned)info.uid,
                        (unsigned)info.euid, (unsigned)info.type_id, (unsigned)w.type);
    if (r != EOK) return false;
    if (info.uid != w.uid || info.euid != w.uid) return false;
    if (w.type != SECPOL_INVALID_TYPE && info.type_id != w.type) return false;
    return true;
}

// the single verified controller pid, 0 when none, -1 when more than one matches (never kill then).
static int find_controller(const Want& w) {
    DIR* d = opendir("/proc");
    if (!d) return 0;
    int found = 0;
    while (dirent* e = readdir(d)) {
        const int pid = atoi(e->d_name);
        if (pid <= 1 || !is_controller(pid, w)) continue;
        found = found == 0 ? pid : -1;
        if (found < 0) break;
    }
    closedir(d);
    return found;
}

struct BeatMsg { uint16_t type; uint16_t sub; int32_t pid_claim; int64_t seq; };  // pid_claim is ignored
static constexpr uint16_t kBeatType = 0x4247;  // above _IO_MAX, never an io message
static constexpr int kCheckPulse = _PULSE_CODE_MINAVAIL;

struct Watch {
    Want want;
    int misses_allowed = 2;
    int cur = 0;        // verified controller pid, 0 when none
    int done_pid = 0;   // the pid we already killed (waiting for slm's restart)
    int missed = 0;
    long beats = 0;     // beats counted from cur since the last check
    long refused = 0;
    long long last_move = 0;
};

// One beat: count it only if the kernel says it came from the verified controller.
static void on_beat(Watch& w, int rcvid, const _msg_info& info) {
    _client_info ci{};
    const bool known = ConnectClientInfo(info.scoid, &ci, 0) != -1;
    const unsigned euid = known ? static_cast<unsigned>(ci.cred.euid) : 0xffffffffu;
    const bool uid_ok = known && euid == static_cast<unsigned>(w.want.uid);
    if (uid_ok && w.cur > 0 && info.pid == w.cur) {
        ++w.beats;
        MsgReply(rcvid, EOK, nullptr, 0);
        return;
    }
    if (uid_ok && is_controller(info.pid, w.want)) {  // a restarted controller the next check will pick up
        MsgReply(rcvid, EOK, nullptr, 0);
        return;
    }
    ++w.refused;
    if (w.refused <= 20 || w.refused % 100 == 0)
        printf("bgwatch: %lld ms beat REFUSED from pid %d euid %u (verified controller %d), %ld refused so far\n", now_ms(),
               info.pid, euid, w.cur, w.refused);
    MsgError(rcvid, EPERM);
}

// One period: find or re-verify the controller, then count a miss if it sent nothing.
static void on_check(Watch& w) {
    if (w.cur == 0 || !is_controller(w.cur, w.want)) {
        const int pid = find_controller(w.want);
        if (pid < 0) { printf("bgwatch: more than one controller matches; not acting\n"); return; }
        if (pid != w.cur) {
            w.cur = pid; w.missed = 0; w.beats = 0; w.last_move = now_ms();
            if (pid) printf("bgwatch: %lld ms watching verified dosectl pid %d\n", now_ms(), pid);
        }
        if (!w.cur) return;
    }
    if (w.cur == w.done_pid) return;
    if (w.beats > 0) { w.beats = 0; w.missed = 0; w.last_move = now_ms(); return; }
    if (++w.missed < w.misses_allowed) return;
    if (!is_controller(w.cur, w.want)) { w.cur = 0; return; }  // re-verify right before the kill
    const int r = kill(w.cur, SIGKILL);
    printf("bgwatch: %lld ms verified dosectl pid %d sent no beat for %lld ms (%d misses): SIGKILL %s\n", now_ms(), w.cur,
           now_ms() - w.last_move, w.missed, r == 0 ? "sent" : strerror(errno));
    w.done_pid = w.cur;
}

int main(int argc, char** argv) {
    const char* name = "bg-watch";
    Want w{"/data/bg/bin/dosectl", 2104, SECPOL_INVALID_TYPE};
    const char* type = "dosectl_t";
    int period = 500, misses = 2, prio = 45;
    const char* user = nullptr;  // --user UID:GID: drop root after mlockall/FIFO/type lookup
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--name") && i + 1 < argc) name = argv[++i];
        else if (!strcmp(argv[i], "--period-ms") && i + 1 < argc) period = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--misses") && i + 1 < argc) misses = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--prio") && i + 1 < argc) prio = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--exe") && i + 1 < argc) w.exe = argv[++i];
        else if (!strcmp(argv[i], "--uid") && i + 1 < argc) w.uid = static_cast<uid_t>(atoi(argv[++i]));
        else if (!strcmp(argv[i], "--type") && i + 1 < argc) type = argv[++i];
        else if (!strcmp(argv[i], "--debug")) g_debug = true;
        else if (!strcmp(argv[i], "--user") && i + 1 < argc) user = argv[++i];
    }
    setvbuf(stdout, nullptr, _IOLBF, 0);
    w.type = secpol_get_type_id(nullptr, type);
    if (mlockall(MCL_CURRENT | MCL_FUTURE) != 0) printf("bgwatch: mlockall: %s\n", strerror(errno));
    sched_param sp{};
    sp.sched_priority = prio;
    if (sched_setscheduler(0, SCHED_FIFO, &sp) == -1) printf("bgwatch: FIFO %d: %s\n", prio, strerror(errno));
    // The channel is created while still root (pathspace for /dev/name/local/<name>). Fixed priority:
    // a beat from the FIFO 30 controller must not pull this thread down to 30.
    const int chid = ChannelCreate(_NTO_CHF_DISCONNECT | _NTO_CHF_COID_DISCONNECT | _NTO_CHF_UNBLOCK | _NTO_CHF_FIXED_PRIORITY);
    dispatch_t* dpp = chid == -1 ? nullptr : dispatch_create_channel(chid, 0);
    name_attach_t* att = dpp ? name_attach(dpp, name, 0) : nullptr;
    if (!att) { printf("bgwatch: channel %s: %s\n", name, strerror(errno)); return 1; }
    const int self = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    sigevent ev;
    SIGEV_PULSE_INIT(&ev, self, prio, kCheckPulse, 0);
    timer_t tid;
    if (self == -1 || timer_create(CLOCK_MONOTONIC, &ev, &tid) == -1) { printf("bgwatch: timer: %s\n", strerror(errno)); return 1; }
    itimerspec its{};
    its.it_value.tv_sec = period / 1000;
    its.it_value.tv_nsec = (period % 1000) * 1000000L;
    its.it_interval = its.it_value;
    timer_settime(tid, 0, &its, nullptr);
    if (user) {
        unsigned u = 0, g = 0;
        if (sscanf(user, "%u:%u", &u, &g) != 2 || setgid(g) != 0 || setuid(u) != 0) {
            printf("bgwatch: drop to %s failed: %s\n", user, strerror(errno));
            return 1;
        }
        printf("bgwatch: running as uid %u gid %u\n", static_cast<unsigned>(getuid()), static_cast<unsigned>(getgid()));
    }
    printf("bgwatch: channel /dev/name/local/%s, controller = exe %s uid %u type %s (id %s), period %d ms, %d misses, FIFO %d\n",
           name, w.exe, static_cast<unsigned>(w.uid), type, w.type == SECPOL_INVALID_TYPE ? "none" : "ok",
           period, misses, prio);

    Watch watch;
    watch.want = w;
    watch.misses_allowed = misses;
    watch.last_move = now_ms();
    int errors = 0;
    for (;;) {
        union { struct _pulse pulse; struct _io_connect io; BeatMsg beat; char raw[256]; } m;
        _msg_info info{};
        const int rcvid = MsgReceive(chid, &m, sizeof m, &info);
        if (rcvid == -1) {
            if (errno == EINTR) continue;
            printf("bgwatch: MsgReceive: %s\n", strerror(errno));
            if (++errors >= 8) return 1;  // slm restarts us; spinning at FIFO --prio would starve the system
            continue;
        }
        errors = 0;
        if (rcvid == 0) {
            if (m.pulse.code == kCheckPulse) on_check(watch);
            else if (m.pulse.code == _PULSE_CODE_DISCONNECT) ConnectDetach(m.pulse.scoid);
            continue;
        }
        if (m.io.type == _IO_CONNECT) { MsgReply(rcvid, EOK, nullptr, 0); continue; }  // name_open()
        if (info.msglen < static_cast<ssize_t>(sizeof(BeatMsg)) || info.srcmsglen > static_cast<ssize_t>(sizeof m) ||
            m.beat.type != kBeatType) {
            MsgError(rcvid, ENOSYS);
            continue;
        }
        on_beat(watch, rcvid, info);
    }
}
