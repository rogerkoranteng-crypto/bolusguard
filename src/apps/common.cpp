#include "common.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <sstream>

#include "rt.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <grp.h>
#include <unistd.h>

namespace bg::app {

std::string Args::str(const std::string& k, const std::string& def) const {
    auto it = kv.find(k);
    return it == kv.end() ? def : it->second;
}

int64_t Args::num(const std::string& k, int64_t def) const {
    auto it = kv.find(k);
    if (it == kv.end()) return def;
    const std::string& s = it->second;
    size_t i = 0;
    bool neg = false;
    if (!s.empty() && s[0] == '-') { neg = true; i = 1; }
    if (i >= s.size()) { std::fprintf(stderr, "--%s: not a number\n", k.c_str()); std::exit(2); }
    int64_t v = 0;
    for (; i < s.size(); ++i) {
        if (s[i] < '0' || s[i] > '9') { std::fprintf(stderr, "--%s: not a whole number: %s\n", k.c_str(), s.c_str()); std::exit(2); }
        v = v * 10 + (s[i] - '0');
    }
    return neg ? -v : v;
}

Args parse_args(int argc, char** argv) {
    Args a;
    for (int i = 1; i < argc; ++i) {
        std::string k = argv[i];
        if (k.rfind("--", 0) != 0) { a.kv["_" + std::to_string(i)] = k; continue; }
        k = k.substr(2);
        if (i + 1 < argc && std::string(argv[i + 1]).rfind("--", 0) != 0) a.kv[k] = argv[++i];
        else a.kv[k] = "1";
    }
    return a;
}

Clock TimeBase::now() const {
    const int64_t w = plat::now_wall_ms();
    return Clock{start_min * 60000 + (w - t0_wall_ms) * speed, w};
}

int64_t TimeBase::wall_for_therapy(int64_t therapy_ms) const {
    return t0_wall_ms + (therapy_ms - start_min * 60000 + speed - 1) / speed;
}

TimeBase time_base(const Args& a) {
    TimeBase t;
    t.t0_wall_ms = a.num("t0", plat::now_wall_ms());
    // --t0-file F (slm runs): one therapy clock shared by cgmfeed, dosectl, bolusguard and pumpd.
    // The file is trusted only when it and its directory are owned by root or by this process's
    // uid or a service uid (2101-2105) and are not group/world writable, so a login cannot pre-create or
    // swap it. The slm start script makes /data/bg/run owned by pumpd's uid 2101, mode 0755; pumpd starts
    // first and creates the file (O_EXCL, 0644). A file that fails the check is ignored and logged: the
    // component then runs on its own clock, it never adopts a value a login supplied.
    if (a.has("t0-file") && !a.has("t0")) {
        const std::string f = a.str("t0-file");
        const std::string dir = f.find('/') == std::string::npos ? "." : f.substr(0, f.rfind('/'));
        auto trusted = [](const struct stat& st) {  // root, this uid, or the service uids 2101-2105
            const bool owner = st.st_uid == 0 || st.st_uid == ::geteuid() || (st.st_uid >= 2101 && st.st_uid <= 2105);
            return owner && (st.st_mode & 022) == 0;
        };
        struct stat ds{};
        if (::stat(dir.empty() ? "/" : dir.c_str(), &ds) != 0 || !trusted(ds)) {
            std::fprintf(stderr, "t0-file: directory %s not trusted (owner %u mode %o); own clock\n", dir.c_str(),
                         static_cast<unsigned>(ds.st_uid), static_cast<unsigned>(ds.st_mode & 07777));
        } else {
            const int fd = ::open(f.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0644);
            if (fd >= 0) {
                char b[32];
                const int n = std::snprintf(b, sizeof b, "%lld\n", static_cast<long long>(t.t0_wall_ms));
                if (::write(fd, b, static_cast<size_t>(n)) != n) std::fprintf(stderr, "t0-file: short write\n");
                ::close(fd);
            } else {
                for (int i = 0; i < 50; ++i) {  // the creator may not have written yet
                    const int rfd = ::open(f.c_str(), O_RDONLY | O_NOFOLLOW);
                    struct stat st{};
                    if (rfd >= 0 && ::fstat(rfd, &st) == 0 && S_ISREG(st.st_mode) && trusted(st)) {
                        char b[32] = {};
                        const ssize_t n = ::read(rfd, b, sizeof b - 1);
                        ::close(rfd);
                        long long v = 0;
                        if (n > 0 && std::sscanf(b, "%lld", &v) == 1 && v > 0) { t.t0_wall_ms = v; break; }
                    } else if (rfd >= 0) {
                        ::close(rfd);
                        std::fprintf(stderr, "t0-file: %s not trusted (owner %u mode %o); own clock\n", f.c_str(),
                                     static_cast<unsigned>(st.st_uid), static_cast<unsigned>(st.st_mode & 07777));
                        break;
                    }
                    sleep_ms(10);
                }
            }
        }
    }
    t.speed = a.num("speed", 1);
    t.start_min = a.num("start-min", 0);
    if (t.speed < 1) t.speed = 1;
    return t;
}

void sleep_ms(int64_t ms) {
    if (ms <= 0) return;
    timespec ts{static_cast<time_t>(ms / 1000), static_cast<long>((ms % 1000) * 1000000)};
    // Resume after a signal with the time left; any other error (EINVAL, EFAULT) ends the sleep
    // instead of spinning on it.
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {}
}

bool read_file(const std::string& path, std::string& out) {
    std::ifstream f(path);
    if (!f) return false;
    std::stringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

bool drop_to_user(const Args& a) {
    if (!a.has("user")) return true;
    unsigned u = 0, g = 0;
    if (std::sscanf(a.str("user").c_str(), "%u:%u", &u, &g) != 2 || u == 0) return false;
    const gid_t gid = static_cast<gid_t>(g);
    (void)setgroups(1, &gid);  // best effort: under a secure policy only setgid/setuid are granted
    if (setgid(gid) != 0 || setuid(static_cast<uid_t>(u)) != 0) return false;
    const uid_t want = static_cast<uid_t>(u);
    return getuid() == want && geteuid() == want && setuid(0) != 0;  // and root cannot be taken back
}

}  // namespace bg::app
