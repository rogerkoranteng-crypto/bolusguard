#include "replay.h"

#include <fstream>
#include <sstream>

namespace bg {

namespace {

bool parse_i32(const std::string& s, int32_t& v) {
    if (s.empty() || s.size() > 9) return false;
    size_t i = 0;
    bool neg = false;
    if (s[0] == '-') { neg = true; i = 1; }
    if (i == s.size()) return false;
    int32_t x = 0;
    for (; i < s.size(); ++i) {
        if (s[i] < '0' || s[i] > '9') return false;
        x = x * 10 + (s[i] - '0');
    }
    v = neg ? -x : x;
    return true;
}

}  // namespace

bool load_recording(const std::string& path, Recording& out, std::string& err) {
    std::ifstream f(path);
    if (!f) { err = "cannot open " + path; return false; }
    Recording r;
    const size_t slash = path.find_last_of('/');
    r.name = path.substr(slash == std::string::npos ? 0 : slash + 1);
    if (r.name.size() > 4 && r.name.compare(r.name.size() - 4, 4, ".csv") == 0) r.name.resize(r.name.size() - 4);
    std::string line;
    int ln = 0;
    bool header = false;
    while (std::getline(f, line)) {
        ++ln;
        if (line.empty() || line[0] == '#') continue;
        if (!header) { header = true; continue; }  // column names
        std::istringstream ss(line);
        std::string cell[5];
        for (int i = 0; i < 5; ++i)
            if (!std::getline(ss, cell[i], ',')) { err = path + ":" + std::to_string(ln) + ": need 5 columns"; return false; }
        ReplayRow row{};
        int32_t susp = 0;
        if (!parse_i32(cell[0], row.minute) || !parse_i32(cell[1], row.cgm_mgdl) || !parse_i32(cell[2], row.bolus_cu) ||
            !parse_i32(cell[3], row.basal_cuh) || !parse_i32(cell[4], susp)) {
            err = path + ":" + std::to_string(ln) + ": not an integer row";
            return false;
        }
        row.suspend = susp != 0;
        if (!r.rows.empty() && row.minute <= r.rows.back().minute) {
            err = path + ":" + std::to_string(ln) + ": minutes must increase";
            return false;
        }
        r.rows.push_back(row);
    }
    if (r.rows.empty()) { err = path + ": no rows"; return false; }
    out = std::move(r);
    return true;
}

int Recording::index_at(int32_t minute) const {
    int lo = 0, hi = static_cast<int>(rows.size()) - 1, ans = -1;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        if (rows[mid].minute <= minute) { ans = mid; lo = mid + 1; }
        else hi = mid - 1;
    }
    return ans;
}

int32_t Recording::cgm_at(int32_t minute, int32_t* sample_minute) const {
    const int i = index_at(minute);
    if (i < 0) return -1;
    if (sample_minute) *sample_minute = rows[i].minute;
    return rows[i].cgm_mgdl;
}

int32_t Recording::basal_at(int32_t minute) const {
    for (int i = index_at(minute); i >= 0; --i)
        if (rows[i].basal_cuh >= 0) return rows[i].basal_cuh;
    return -1;
}

}  // namespace bg
