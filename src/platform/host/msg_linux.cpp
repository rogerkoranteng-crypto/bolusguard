// Host stand-in for QNX message passing, used only to run and test the processes on Linux.
//
// Each server listens on <run_dir>/<name>.sock (SOCK_SEQPACKET keeps message boundaries).
// A client blocks in send() until the reply arrives, like MsgSend(). Replies carry a 4-byte
// status prefix so MsgError() can be represented. Deadline and periodic timers become pulses
// returned from receive(), as timer_create(SIGEV_PULSE) does on QNX. A closed connection becomes
// a PC_DISCONNECT pulse, standing in for _PULSE_CODE_DISCONNECT.
//
// Not reproduced here: priority inheritance, kernel-enforced security types, real-time
// scheduling. Permission checks use the sender's executable name (SO_PEERCRED + /proc).
#include <cerrno>
#include <climits>
#include <cstring>
#include <deque>
#include <map>
#include <poll.h>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <vector>

#include "ipc.h"
#include "rt.h"

namespace bg::plat {

namespace {

std::string g_run_dir = "/tmp/bolusguard";

std::string sock_path(const char* name) { return g_run_dir + "/" + name + ".sock"; }

std::string peer_exe(int fd) {
    ucred cr{};
    socklen_t l = sizeof cr;
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cr, &l) != 0) return "";
    char link[64], path[PATH_MAX];
    std::snprintf(link, sizeof link, "/proc/%d/exe", cr.pid);
    const ssize_t n = readlink(link, path, sizeof path - 1);
    if (n <= 0) return "";
    path[n] = 0;
    const char* slash = std::strrchr(path, '/');
    return slash ? slash + 1 : path;
}

bool allowed(const std::string& exe, Perm p) {
    switch (p) {
        case Perm::Command: return exe == "dosectl" || exe == "dosectl-test";  // test build of the controller
        case Perm::Cgm: return exe == "cgmfeed";
        case Perm::Query: return !exe.empty();
        case Perm::Ack: return exe == "bgconsole" || exe == "bg-e2e" || exe == "bgprobe";
        case Perm::PumpWrite: return exe == "bolusguard";
        case Perm::PumpRead: return !exe.empty();
    }
    return false;
}

class HostServer final : public Server {
public:
    explicit HostServer(int lfd) : lfd_(lfd) {}
    ~HostServer() override {
        for (auto& c : conns_) ::close(c.first);
        ::close(lfd_);
    }

    Rx receive(void* buf, size_t cap) override {
        for (;;) {
            if (!pending_.empty()) {
                Rx r = pending_.front();
                pending_.pop_front();
                return r;
            }
            const int64_t now = now_wall_ms();
            if (deadline_ >= 0 && now >= deadline_) {
                deadline_ = -1;
                return pulse(PC_DEADLINE, 0);
            }
            for (auto& p : periodic_)
                if (now >= p.second.next) {
                    p.second.next += p.second.period;
                    if (p.second.next <= now) p.second.next = now + p.second.period;
                    return pulse(p.first, 0);
                }
            int64_t wake = -1;
            auto take = [&wake](int64_t t) { if (t >= 0 && (wake < 0 || t < wake)) wake = t; };
            take(deadline_);
            for (auto& p : periodic_) take(p.second.next);
            const int timeout = wake < 0 ? -1 : static_cast<int>(wake > now ? wake - now : 0);

            std::vector<pollfd> fds;
            fds.push_back({lfd_, POLLIN, 0});
            for (auto& c : conns_) fds.push_back({c.first, POLLIN, 0});
            const int n = ::poll(fds.data(), fds.size(), timeout);
            if (n < 0) {
                if (errno == EINTR) continue;
                Rx r;
                r.kind = Rx::Error;
                r.err = errno;
                return r;
            }
            if (n == 0) continue;
            if (fds[0].revents & POLLIN) {
                const int cfd = ::accept(lfd_, nullptr, nullptr);
                if (cfd >= 0) conns_[cfd] = peer_exe(cfd);
            }
            // Round-robin over ready connections so one chatty client cannot starve the rest.
            const size_t m = fds.size() - 1;
            for (size_t k = 0; k < m; ++k) {
                const size_t i = 1 + (rr_ + k) % (m ? m : 1);
                if (i >= fds.size() || !(fds[i].revents & (POLLIN | POLLHUP | POLLERR))) continue;
                rr_ = (rr_ + k + 1) % (m ? m : 1);
                const int fd = fds[i].fd;
                const ssize_t got = ::recv(fd, buf, cap, 0);
                if (got <= 0) {
                    ::close(fd);
                    conns_.erase(fd);
                    return pulse(PC_DISCONNECT, fd);
                }
                Rx r;
                r.kind = Rx::Message;
                r.rcvid = fd;
                r.conn = fd;
                r.len = static_cast<size_t>(got);
                return r;
            }
        }
    }

    int reply(int rcvid, const void* data, size_t len) override {
        std::vector<unsigned char> out(4 + len);
        const int32_t ok = 0;
        std::memcpy(out.data(), &ok, 4);
        if (len) std::memcpy(out.data() + 4, data, len);
        return ::send(rcvid, out.data(), out.size(), MSG_NOSIGNAL) < 0 ? -errno : 0;
    }

    int reply_error(int rcvid, int err) override {
        const int32_t e = err;
        return ::send(rcvid, &e, 4, MSG_NOSIGNAL) < 0 ? -errno : 0;
    }

    bool permitted(const Rx& rx, Perm p) override {
        auto it = conns_.find(rx.conn);
        return it != conns_.end() && allowed(it->second, p);
    }

    void arm_deadline(int64_t abs_wall_ms) override { deadline_ = abs_wall_ms; }

    void set_periodic(int code, int period_ms) override {
        if (period_ms <= 0) { periodic_.erase(code); return; }
        periodic_[code] = Periodic{period_ms, now_wall_ms() + period_ms};
    }

    int channel_id() const override { return lfd_; }

private:
    static Rx pulse(int code, int value) {
        Rx r;
        r.kind = Rx::Pulse;
        r.pulse_code = code;
        r.pulse_value = value;
        r.conn = code == PC_DISCONNECT ? value : -1;
        return r;
    }
    struct Periodic { int64_t period; int64_t next; };
    int lfd_;
    std::map<int, std::string> conns_;
    std::deque<Rx> pending_;
    int64_t deadline_ = -1;
    std::map<int, Periodic> periodic_;
    size_t rr_ = 0;
};

class HostClient final : public Client {
public:
    explicit HostClient(int fd) : fd_(fd) {}
    ~HostClient() override { ::close(fd_); }

    int send(const void* msg, size_t len, void* reply, size_t rcap) override {
        if (::send(fd_, msg, len, MSG_NOSIGNAL) < 0) return -errno;
        pollfd p{fd_, POLLIN, 0};
        const int n = ::poll(&p, 1, 3000);
        if (n == 0) return -ETIMEDOUT;
        if (n < 0) return -errno;
        std::vector<unsigned char> in(4 + rcap);
        const ssize_t got = ::recv(fd_, in.data(), in.size(), 0);
        if (got == 0) return -EPIPE;
        if (got < 4) return got < 0 ? -errno : -EPROTO;
        int32_t st;
        std::memcpy(&st, in.data(), 4);
        if (st != 0) return -st;
        const size_t body = static_cast<size_t>(got) - 4;
        if (reply && body) std::memcpy(reply, in.data() + 4, body < rcap ? body : rcap);
        return static_cast<int>(body);
    }

private:
    int fd_;
};

}  // namespace

void set_run_dir(const char* dir) { g_run_dir = dir; }
const char* run_dir() { return g_run_dir.c_str(); }

std::unique_ptr<Server> Server::attach(const char* name, int pulse_prio) {
    (void)pulse_prio;
    ::mkdir(g_run_dir.c_str(), 0700);
    const std::string path = sock_path(name);
    ::unlink(path.c_str());
    const int fd = ::socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (fd < 0) return nullptr;
    sockaddr_un a{};
    a.sun_family = AF_UNIX;
    if (path.size() >= sizeof a.sun_path) { ::close(fd); return nullptr; }
    std::memcpy(a.sun_path, path.c_str(), path.size() + 1);
    if (::bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 || ::listen(fd, 16) != 0) {
        ::close(fd);
        return nullptr;
    }
    return std::unique_ptr<Server>(new HostServer(fd));
}

std::unique_ptr<Client> Client::open(const char* name) {
    const std::string path = sock_path(name);
    const int fd = ::socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (fd < 0) return nullptr;
    sockaddr_un a{};
    a.sun_family = AF_UNIX;
    if (path.size() >= sizeof a.sun_path) { ::close(fd); return nullptr; }
    std::memcpy(a.sun_path, path.c_str(), path.size() + 1);
    if (::connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
        ::close(fd);
        return nullptr;
    }
    return std::unique_ptr<Client>(new HostClient(fd));
}

}  // namespace bg::plat
