// QNX native message passing for bolusguard.
//
// Server: name_attach() gives a channel reachable as /dev/name/local/<name>. One thread blocks in
// MsgReceive(). Deadlines are a one-shot timer_create() timer that delivers a pulse to the same
// channel, so the supervisor never polls and never sleeps: it is either handling something or
// RECEIVE-blocked. When a client process dies or closes its connection the kernel sends
// _PULSE_CODE_DISCONNECT, which we surface as PC_DISCONNECT with the server connection id.
//
// Priority: the channel is created with _NTO_CHF_FIXED_PRIORITY, so the receive thread keeps
// bolusguard's own priority (50, above the procnto -P 21 user cap) for every message and pulse.
// With priority inheritance a message from a priority-10 sender left the thread at 10, and a
// uid-1000 4x FIFO-20 spinner then starved the supervisor (pidin: bolusguard 10f) until the pump
// dead-man tripped. Senders still need a channel-connect rule and a class permission.
//
// Permissions: each request kind is a permission in the custom class "bolusguard" of the
// security policy (system/secpol/bolusguard.pol), checked with secpol_check_permission()
// against the sender's type. The kernel already refused the connection to anyone without a
// channel-connect rule; this check decides what a connected sender may ask for.
//
// Docs: name_attach https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/n/name_attach.html
//       MsgReceive  https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgreceive.html
//       timer_create https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/t/timer_create.html
//       secpol_check_permission https://www.qnx.com/developers/docs/8.0/com.qnx.doc.security.system/topic/secpol_check_permission.html
#include <cerrno>
#include <map>
#include <cstring>
#include <ctime>
#include <secpol/secpol.h>
#include <sys/dispatch.h>
#include <sys/iomsg.h>
#include <sys/neutrino.h>

#include "ipc.h"
#include "rt.h"

namespace bg::plat {

namespace {

std::string g_run_dir = "/dev/shmem/bolusguard";  // a copy: callers pass args.str(...).c_str() temporaries

struct PermTable {
    secpol_permission_t* p[6] = {};
    uint32_t self_type = 0;  // the object type the rules name: bolusguard_t
    bool loaded = false;
    void load() {
        if (loaded) return;
        loaded = true;
        // Looked up by name, before the process drops to its runtime type, so the rules can
        // always be written against bolusguard_t.
        self_type = secpol_get_type_id(nullptr, "bolusguard_t");
        if (self_type == SECPOL_INVALID_TYPE) self_type = secpol_type_id();
        p[static_cast<int>(Perm::Command)] = secpol_get_permission(nullptr, "bolusguard", "command", 0);
        p[static_cast<int>(Perm::Cgm)] = secpol_get_permission(nullptr, "bolusguard", "cgm", 0);
        p[static_cast<int>(Perm::Query)] = secpol_get_permission(nullptr, "bolusguard", "query", 0);
        p[static_cast<int>(Perm::Ack)] = secpol_get_permission(nullptr, "bolusguard", "ack", 0);
        p[static_cast<int>(Perm::PumpWrite)] = secpol_get_permission(nullptr, "pump", "command", 0);
        p[static_cast<int>(Perm::PumpRead)] = secpol_get_permission(nullptr, "pump", "status", 0);
    }
};
PermTable g_perms;

class QnxServer final : public Server {
public:
    bool init(const char* name, int pulse_prio) {
        // Same flags name_attach() uses for its own channel, plus fixed priority.
#ifdef BG_ABLATE_FIXED_PRIORITY
        // Never shipped: bg_platform_noprio (CMakeLists.txt) builds the test-only bolusguard-noprio
        // with priority inheritance back on, to measure what the flag buys (tools/qnx_ablations_qnx.sh).
        const int chid = ChannelCreate(_NTO_CHF_DISCONNECT | _NTO_CHF_COID_DISCONNECT | _NTO_CHF_UNBLOCK);
#else
        const int chid = ChannelCreate(_NTO_CHF_DISCONNECT | _NTO_CHF_COID_DISCONNECT | _NTO_CHF_UNBLOCK |
                                       _NTO_CHF_FIXED_PRIORITY);
#endif
        if (chid == -1) return false;
        dpp_ = dispatch_create_channel(chid, 0);
        if (!dpp_) return false;
        att_ = name_attach(dpp_, name, 0);
        if (!att_) return false;
        self_coid_ = ConnectAttach(0, 0, att_->chid, _NTO_SIDE_CHANNEL, 0);
        if (self_coid_ == -1) return false;
        struct sigevent ev;
        SIGEV_PULSE_INIT(&ev, self_coid_, pulse_prio, PC_DEADLINE, 0);
        if (timer_create(CLOCK_MONOTONIC, &ev, &deadline_timer_) == -1) return false;
        prio_ = pulse_prio;
        g_perms.load();
        return true;
    }

    ~QnxServer() override {
        if (att_) name_detach(att_, 0);
    }

    Rx receive(void* buf, size_t cap) override {
        for (;;) {
            struct _msg_info info;
            const int rcvid = MsgReceive(att_->chid, buf, cap, &info);
            Rx r;
            if (rcvid == -1) {
                if (errno == EINTR) continue;
                r.kind = Rx::Error;
                r.err = errno;
                return r;
            }
            if (rcvid == 0) {
                struct _pulse p;
                std::memcpy(&p, buf, sizeof p);
                if (p.code == _PULSE_CODE_DISCONNECT) {
                    // The client is gone; release our side and report which connection it was.
                    ConnectDetach(p.scoid);
                    r.kind = Rx::Pulse;
                    r.pulse_code = PC_DISCONNECT;
                    r.pulse_value = p.scoid;
                    r.conn = p.scoid;
                    return r;
                }
                if (p.code == _PULSE_CODE_COIDDEATH) {
                    // A server we hold a connection to (the pump driver) died. The check
                    // is the one ChannelCreate() documents for stale COIDDEATH pulses. The owner
                    // of the connection (e.g. the pump fd) closes it; we only report it.
                    const int coid = p.value.sival_int;
                    if (ConnectServerInfo(0, coid, nullptr) == coid) continue;  // stale pulse
                    r.kind = Rx::Pulse;
                    r.pulse_code = PC_SERVER_GONE;
                    r.pulse_value = coid;
                    return r;
                }
                if (p.code == _PULSE_CODE_UNBLOCK) continue;  // we reply promptly; nothing to cancel
                if (p.code < 0) continue;  // other kernel pulses carry nothing for us
                r.kind = Rx::Pulse;
                r.pulse_code = p.code;
                r.pulse_value = p.value.sival_int;
                return r;
            }
            uint16_t type = 0;
            std::memcpy(&type, buf, sizeof type);
            if (type == _IO_CONNECT) {  // name_open() handshake
                MsgReply(rcvid, EOK, nullptr, 0);
                continue;
            }
            if (type > _IO_BASE && type <= _IO_MAX) {  // stray file-system messages
                MsgError(rcvid, ENOSYS);
                continue;
            }
            if (info.srcmsglen < 0 || static_cast<size_t>(info.srcmsglen) > cap) {  // longer than any valid message: refuse it, never judge a truncated copy
                MsgError(rcvid, EMSGSIZE);
                continue;
            }
            r.kind = Rx::Message;
            r.rcvid = rcvid;
            r.conn = info.scoid;
            r.len = info.msglen;  // bytes received; a size that does not match the type fails validation
            last_info_ = info;
            last_rcvid_ = rcvid;
            return r;
        }
    }

    int reply(int rcvid, const void* data, size_t len) override {
        return MsgReply(rcvid, EOK, data, len) == -1 ? -errno : 0;
    }

    int reply_error(int rcvid, int err) override { return MsgError(rcvid, err) == -1 ? -errno : 0; }

    bool permitted(const Rx& rx, Perm p) override {
        if (rx.rcvid != last_rcvid_) return false;
        secpol_permission_t* perm = g_perms.p[static_cast<int>(p)];
        // With a policy in force, a missing class or permission means "denied". Without one,
        // libsecpol falls back to SECPOL_<class>_<perm>_GID / root checks (see docs).
        return secpol_check_permission(&last_info_, g_perms.self_type, perm) == 0;
    }

    void arm_deadline(int64_t abs_wall_ms) override {
        struct itimerspec its;
        std::memset(&its, 0, sizeof its);
        if (abs_wall_ms >= 0) {
            its.it_value.tv_sec = abs_wall_ms / 1000;
            its.it_value.tv_nsec = (abs_wall_ms % 1000) * 1000000L;
            if (its.it_value.tv_sec == 0 && its.it_value.tv_nsec == 0) its.it_value.tv_nsec = 1;
        }
        timer_settime(deadline_timer_, TIMER_ABSTIME, &its, nullptr);  // zero value disarms
    }

    void set_periodic(int code, int period_ms) override {
        // One timer per pulse code, created once and re-armed on later calls.
        timer_t t;
        auto it = periodic_.find(code);
        if (it != periodic_.end()) {
            t = it->second;
        } else {
            struct sigevent ev;
            SIGEV_PULSE_INIT(&ev, self_coid_, prio_, code, 0);
            if (timer_create(CLOCK_MONOTONIC, &ev, &t) == -1) return;
            periodic_[code] = t;
        }
        struct itimerspec its;
        its.it_value.tv_sec = period_ms / 1000;
        its.it_value.tv_nsec = (period_ms % 1000) * 1000000L;
        its.it_interval = its.it_value;
        timer_settime(t, 0, &its, nullptr);
    }

    int channel_id() const override { return att_ ? att_->chid : -1; }

private:
    name_attach_t* att_ = nullptr;
    dispatch_t* dpp_ = nullptr;
    int self_coid_ = -1;
    timer_t deadline_timer_{};
    int prio_ = 10;
    struct _msg_info last_info_ {};
    int last_rcvid_ = -1;
    std::map<int, timer_t> periodic_;
};

class QnxClient final : public Client {
public:
    explicit QnxClient(int coid) : coid_(coid) {}
    ~QnxClient() override { name_close(coid_); }

    int send(const void* msg, size_t len, void* reply, size_t rcap) override {
        // MsgSend returns the status the server passed to MsgReply (EOK = 0) or -1 with errno
        // from MsgError; it does not report the reply length. Callers therefore read lengths
        // from the reply itself (QueryReplyHeader::count) and never trust this return value as
        // a byte count beyond "at most rcap".
        const long r = MsgSend(coid_, msg, len, reply, rcap);
        if (r == -1) return -errno;
        return static_cast<int>(rcap);
    }

private:
    int coid_;
};

}  // namespace

void set_run_dir(const char* dir) { g_run_dir = dir; }
const char* run_dir() { return g_run_dir.c_str(); }

std::unique_ptr<Server> Server::attach(const char* name, int pulse_prio) {
    std::unique_ptr<QnxServer> s(new QnxServer);
    if (!s->init(name, pulse_prio)) return nullptr;
    return s;
}

std::unique_ptr<Client> Client::open(const char* name) {
    const int coid = name_open(name, 0);
    if (coid == -1) {
        static int last_errno = 0;  // log each new reason once; the callers retry every 20 ms
        if (errno != last_errno) {
            last_errno = errno;
            log_line(LogLevel::Warning, "name_open(%s) failed: errno %d (%s)", name, errno, std::strerror(errno));
        }
        return nullptr;
    }
    return std::unique_ptr<Client>(new QnxClient(coid));
}

}  // namespace bg::plat
