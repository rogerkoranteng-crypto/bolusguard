// Small helpers shared by the bolusguard processes: arguments and the shared therapy clock.
#pragma once
#include <cstdint>
#include <map>
#include <string>

#include "supervisor.h"

namespace bg::app {

struct Args {
    std::map<std::string, std::string> kv;
    bool has(const std::string& k) const { return kv.count(k) != 0; }
    std::string str(const std::string& k, const std::string& def = "") const;
    int64_t num(const std::string& k, int64_t def) const;  // strict integer or exit(2)
};
Args parse_args(int argc, char** argv);  // --key value and bare --flag

// Every process derives therapy time from the same origin, so they agree without talking:
// therapy_ms = start_min * 60000 + (wall_ms - t0_wall_ms) * speed
struct TimeBase {
    int64_t t0_wall_ms = 0;
    int64_t speed = 1;
    int64_t start_min = 0;
    Clock now() const;
    int64_t wall_for_therapy(int64_t therapy_ms) const;
    int32_t window_minute(int64_t therapy_ms) const {
        const int64_t d = therapy_ms - start_min * 60000;
        return static_cast<int32_t>(d >= 0 ? d / 60000 : -1 - (-d - 1) / 60000);  // floor
    }
};
TimeBase time_base(const Args& a);

// --user UID:GID: after setup (name attach, priority, pump open), switch to an ordinary user.
// Returns false if the switch was asked for and refused; callers exit rather than run as root.
bool drop_to_user(const Args& a);

void sleep_ms(int64_t ms);
bool read_file(const std::string& path, std::string& out);

}  // namespace bg::app
