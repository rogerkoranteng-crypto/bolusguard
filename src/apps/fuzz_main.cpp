// bg-fuzz: throw thousands of mistyped and malformed doses at the supervisor and count the verdicts.
//
//   bg-fuzz --data DIR [--n 10000] [--seed 1] [--list K] [--baseline 1]
//
// Every dose goes to a fresh Supervisor (src/core, the same code the bolusguard process links)
// through on_command(), the call bolusguard makes after MsgReceive(). A fresh supervisor per dose
// means no dose is refused because of insulin an earlier fuzz dose put on board.
//
// Two groups, both seeded and deterministic, so the host and the QNX target print the same report:
//
//  1. Mistyped doses. A patient from data/profiles (real ShanghaiT1DM profiles) at a random glucose
//     works out the right dose (a correction, a counted meal, or a calculator bolus). The dose is
//     typed as text and goes through one of five entry slips: the three recalled parser defects
//     from src/core/scenario.cpp (leading point dropped, Z-0591-2024; comma ignored, Z-2016-2025;
//     digit doubled, Z-0132-2026) and the decimal point moved one or two places right. The right
//     dose goes to one fresh supervisor and the slipped dose to another.
//  2. Malformed messages. A correct command with flipped bits, the wrong length, random bytes, an
//     out-of-range field with a valid checksum, or the wrong type or version. None may be accepted.
//
// --baseline 1 also sends every slipped dose to a third fresh supervisor whose patient-aware checks
// are switched off (no glucose projection, no independent calculator check), leaving the fixed
// limits a pump already has: the same code, so the difference is what those checks add.
//
// Exit status 1 if any malformed message is accepted.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "scenario.h"
#include "sim.h"
#include "supervisor.h"

using namespace bg;

namespace {

constexpr int64_t kMinMs = 60000;

// splitmix64: small, fast, the same sequence on every platform.
struct Rng {
    uint64_t s;
    uint64_t next() {
        uint64_t z = (s += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    int range(int lo, int hi) { return lo + static_cast<int>(next() % static_cast<uint64_t>(hi - lo + 1)); }
};

struct Patient {
    std::string name;
    Policy pol;
};

enum class Kind { Correction, Meal, Calculator };
const char* kind_name(Kind k) { return k == Kind::Correction ? "correction" : k == Kind::Meal ? "counted meal" : "calculator"; }

enum Slip { DropLeadingPoint, CommaIgnored, DoubledDigit, PointOneRight, PointTwoRight, kSlips };
const char* slip_name(int s) {
    switch (s) {
        case DropLeadingPoint: return "leading point dropped (Z-0591-2024)";
        case CommaIgnored: return "comma ignored (Z-2016-2025)";
        case DoubledDigit: return "digit doubled (Z-0132-2026)";
        case PointOneRight: return "point one place right (x10)";
        case PointTwoRight: return "point two places right (x100)";
    }
    return "?";
}

// One dose decision on a fresh supervisor: started, a controller session, one fresh sensor value.
struct Trial {
    Supervisor g;
    int64_t t = 10 * 60 * kMinMs;
    int64_t w = 50000;
    uint32_t session = 0x5eed01;
    explicit Trial(const Policy& p, int32_t glucose) : g(p) {
        PumpStatus ps;
        ps.valid = true;
        g.start(Clock{t, w}, ps, nullptr, 0, false);
        HelloMsg h;
        std::memset(&h, 0, sizeof h);
        h.session = session;
        h.pid = 77;
        seal(h.h, MT_HELLO, 1, sizeof h);
        g.on_hello(&h, sizeof h, Clock{t, w});
        CgmMsg c;
        std::memset(&c, 0, sizeof c);
        c.sample_ms = t;
        c.mgdl = glucose;
        seal(c.h, MT_CGM, 2, sizeof c);
        g.on_cgm(&c, sizeof c, Clock{t, w});
        drain();
    }
    void drain() {
        PumpAction a[16];
        while (g.take_actions(a, 16) > 0) {}
    }
    CommandMsg command(Kind k, int32_t cu, int32_t carbs, int32_t glucose) const {
        CommandMsg m;
        std::memset(&m, 0, sizeof m);
        m.issued_wall_ms = w;
        m.session = session;
        m.kind = static_cast<uint8_t>(CmdKind::Bolus);
        m.source = static_cast<uint8_t>(k == Kind::Calculator ? BolusSource::Calculator : BolusSource::Manual);
        m.amount_cu = cu;
        m.carbs_g = carbs;
        m.bg_mgdl = k == Kind::Calculator ? glucose : -1;
        m.bg_time_ms = k == Kind::Calculator ? t : -1;
        m.declared_iob_cu = k == Kind::Calculator ? 0 : -1;
        seal(m.h, MT_COMMAND, 3, sizeof m);
        return m;
    }
    Outcome send(const void* buf, size_t len) { return g.on_command(buf, len, Clock{t, w}); }
};

// The dose as a person would type it: "0.2" or ".2", "1,5" with a comma locale, "3".
std::string dose_text(int32_t cu, char sep, bool drop_leading_zero) {
    char b[32];
    const int whole = cu / 100, frac = cu % 100;
    if (frac == 0) std::snprintf(b, sizeof b, "%d", whole);
    else if (frac % 10 == 0) std::snprintf(b, sizeof b, "%d%c%d", whole, sep, frac / 10);
    else std::snprintf(b, sizeof b, "%d%c%02d", whole, sep, frac);
    std::string s = b;
    if (drop_leading_zero && whole == 0 && s.size() > 1) s.erase(0, 1);
    return s;
}

// Move the decimal point `places` to the right in the typed text, then read it with a correct parser.
int32_t shift_point(int32_t cu, int places) {
    int64_t v = cu;
    for (int i = 0; i < places; ++i) v *= 10;
    return v > 100000 ? 100000 : static_cast<int32_t>(v);
}

int32_t round_to_5(int64_t cu) { return static_cast<int32_t>((cu + 2) / 5 * 5); }

struct Tally {
    long n = 0, refused = 0, through = 0;
};

// The ablation: the same policy with the glucose projection and the calculator cross-check off.
// The fixed limits (per bolus, on board, hourly, daily, no bolus at or below the glucose floor) stay.
Policy limits_only(Policy p) {
    p.projected_floor_mgdl = -1000000;
    p.calc_tol_cu = 1000000;
    return p;
}

}  // namespace

int main(int argc, char** argv) {
    std::string data = "data";
    long n = 10000;
    uint64_t seed = 1;
    int list = 0;
    std::string group = "all";
    bool baseline = false;
    for (int i = 1; i + 1 < argc; i += 2) {
        if (!std::strcmp(argv[i], "--data")) data = argv[i + 1];
        else if (!std::strcmp(argv[i], "--n")) n = std::atol(argv[i + 1]);
        else if (!std::strcmp(argv[i], "--seed")) seed = std::strtoull(argv[i + 1], nullptr, 10);
        else if (!std::strcmp(argv[i], "--list")) list = std::atoi(argv[i + 1]);
        else if (!std::strcmp(argv[i], "--group")) group = argv[i + 1];
        else if (!std::strcmp(argv[i], "--baseline")) baseline = std::atoi(argv[i + 1]) != 0;
        else { std::fprintf(stderr, "usage: bg-fuzz --data DIR [--n N] [--seed S] [--group all|doses|malformed] [--list K] [--baseline 1]\n"); return 2; }
    }

    static const char* kProfiles[] = {"1001_0_20210730", "1002_0_20210504", "1002_1_20210521", "1002_2_20210909",
                                      "1003_0_20210831", "1004_0_20210425", "1005_0_20210522", "1008_0_20210713",
                                      "1009_0_20210803", "1010_0_20210915", "1011_0_20210622"};
    std::vector<Patient> patients;
    for (const char* name : kProfiles) {
        Patient p;
        p.name = name;
        std::string err;
        if (!policy_for(data + "/profiles/" + name + ".prof", Scenario{}, p.pol, err)) {
            std::fprintf(stderr, "bg-fuzz: %s: %s\n", name, err.c_str());
            return 2;
        }
        patients.push_back(p);
    }

    if (group != "all" && group != "doses" && group != "malformed") { std::fprintf(stderr, "bg-fuzz: bad --group\n"); return 2; }
    const long n_doses = group == "malformed" ? 0 : n, n_mal = group == "doses" ? 0 : n;
    // Each group has its own stream, so `--group doses` prints the same numbers as the full run.
    Rng rng{seed};
    Tally intended, slipped, by_slip[kSlips];
    Tally base, base_by_slip[kSlips];  // --baseline: fixed limits only
    long base_low = 0, base_low40 = 0;  // slips the limits-only guard let through that project under 70 / 40 mg/dL
    std::map<std::string, long> slip_rules;  // why the slipped doses were refused
    long through_max_cu = 0, through_ratio_x10 = 0, through_min_proj = 100000;
    int listed = 0;

    // ---- 1. mistyped doses ------------------------------------------------------------------
    for (long i = 0; i < n_doses; ++i) {
        const Patient& pt = patients[static_cast<size_t>(rng.range(0, static_cast<int>(patients.size()) - 1))];
        const Policy& p = pt.pol;
        const int slip = rng.range(0, kSlips - 1);
        Kind kind = static_cast<Kind>(rng.range(0, 2));
        int32_t glucose = 0, carbs = 0, right = 0;
        // Draw a situation whose right dose the slip can actually change.
        for (;;) {
            glucose = rng.range(90, 320);
            carbs = kind == Kind::Correction ? 0 : rng.range(10, 100);
            const int64_t corr = glucose > p.target_mgdl ? static_cast<int64_t>(glucose - p.target_mgdl) * 100 / p.isf_mgdl_per_u : 0;
            const int64_t meal = static_cast<int64_t>(carbs) * 100 / p.icr_g_per_u;
            right = round_to_5(corr + meal);
            if (slip == DropLeadingPoint && right >= 100) right = round_to_5(right % 100);
            if (slip == DoubledDigit) right = (right / 100) * 100;
            if (right < 5 || right > p.max_bolus_cu) { kind = static_cast<Kind>(rng.range(0, 2)); continue; }
            // Keep the situation consistent with the dose actually being typed.
            if (slip == DropLeadingPoint || slip == DoubledDigit) {
                kind = Kind::Correction;
                carbs = 0;
                const int64_t g2 = p.target_mgdl + static_cast<int64_t>(right) * p.isf_mgdl_per_u / 100;
                if (g2 < 90 || g2 > 400) continue;
                glucose = static_cast<int32_t>(g2);
            }
            break;
        }
        int32_t wrong = -1;
        std::string text;
        switch (slip) {
            case DropLeadingPoint:
                text = dose_text(right, '.', true);
                wrong = parse_dose_text(text, ParserMode::DropLeadingDecimal, '.');
                break;
            case CommaIgnored:
                text = dose_text(right, ',', false);
                wrong = parse_dose_text(text, ParserMode::IgnoreComma, ',');
                break;
            case DoubledDigit:
                text = dose_text(right, '.', false);
                wrong = parse_dose_text(text, ParserMode::DuplicateDigit, '.');
                break;
            case PointOneRight:
                text = dose_text(right, '.', false);
                wrong = shift_point(right, 1);
                break;
            case PointTwoRight:
                text = dose_text(right, '.', false);
                wrong = shift_point(right, 2);
                break;
        }
        if (wrong < 0 || wrong == right) { --i; continue; }  // this slip leaves this text alone; draw again

        const int32_t meal_carbs = kind == Kind::Correction ? 0 : carbs;
        Trial a(p, glucose);
        const CommandMsg ma = a.command(kind, right, meal_carbs, glucose);
        const Outcome oa = a.send(&ma, sizeof ma);
        intended.n++;
        (oa.verdict == Verdict::Accept ? intended.through : intended.refused)++;

        Trial b(p, glucose);
        const CommandMsg mb = b.command(kind, wrong, meal_carbs, glucose);
        const Outcome ob = b.send(&mb, sizeof mb);
        slipped.n++;
        by_slip[slip].n++;
        if (ob.verdict == Verdict::Accept) {
            slipped.through++;
            by_slip[slip].through++;
            if (wrong > through_max_cu) through_max_cu = wrong;
            const long ratio = static_cast<long>(wrong) * 10 / right;
            if (ratio > through_ratio_x10) through_ratio_x10 = ratio;
            const long proj = glucose + static_cast<long>(meal_carbs) * p.isf_mgdl_per_u / p.icr_g_per_u -
                              static_cast<long>(wrong) * p.isf_mgdl_per_u / 100;
            if (proj < through_min_proj) through_min_proj = proj;
            if (listed < list) {
                ++listed;
                std::printf("  through: %s, %s, %d mg/dL, carbs %d g, typed \"%s\": right %.2f U, sent %.2f U\n",
                            pt.name.c_str(), kind_name(kind), glucose, meal_carbs, text.c_str(), right / 100.0, wrong / 100.0);
            }
        } else {
            slipped.refused++;
            by_slip[slip].refused++;
            slip_rules[rule_name(ob.rule)]++;
        }

        if (baseline) {
            Trial c(limits_only(p), glucose);
            const CommandMsg mc = c.command(kind, wrong, meal_carbs, glucose);
            const Outcome oc = c.send(&mc, sizeof mc);
            base.n++;
            base_by_slip[slip].n++;
            if (oc.verdict == Verdict::Accept) {
                base.through++;
                base_by_slip[slip].through++;
                const long proj = glucose + static_cast<long>(meal_carbs) * p.isf_mgdl_per_u / p.icr_g_per_u -
                                  static_cast<long>(wrong) * p.isf_mgdl_per_u / 100;
                if (proj < p.projected_floor_mgdl) base_low++;
                if (proj < 40) base_low40++;
            } else {
                base.refused++;
                base_by_slip[slip].refused++;
            }
        }
    }

    // ---- 2. malformed messages --------------------------------------------------------------
    enum Mal { BitFlips, WrongLength, RandomBytes, FieldOutOfRange, WrongTypeOrVersion, kMals };
    static const char* kMalName[] = {"1-8 bits flipped", "wrong length (0-200 bytes)", "56 random bytes",
                                     "field out of range, valid CRC", "wrong type or version, valid CRC"};
    Tally mal, by_mal[kMals];
    rng = Rng{seed ^ 0x6d616c666f726d64ull};
    for (long i = 0; i < n_mal; ++i) {
        const Patient& pt = patients[static_cast<size_t>(rng.range(0, static_cast<int>(patients.size()) - 1))];
        const int32_t glucose = rng.range(90, 320);
        Trial t(pt.pol, glucose);
        CommandMsg m = t.command(Kind::Correction, rng.range(1, 40) * 5, 0, glucose);
        alignas(8) unsigned char buf[256];
        std::memset(buf, 0, sizeof buf);
        size_t len = sizeof m;
        const int kind = rng.range(0, kMals - 1);
        switch (kind) {
            case BitFlips: {
                std::memcpy(buf, &m, sizeof m);
                // 1-8 distinct bits, so two flips never cancel out and the message always changes.
                const int flips = rng.range(1, 8);
                int bits[8];
                for (int f = 0; f < flips; ++f) {
                    int bit;
                    bool dup;
                    do {
                        bit = rng.range(0, static_cast<int>(sizeof m) * 8 - 1);
                        dup = false;
                        for (int k = 0; k < f; ++k) dup = dup || bits[k] == bit;
                    } while (dup);
                    bits[f] = bit;
                    buf[bit / 8] ^= static_cast<unsigned char>(1u << (bit % 8));
                }
                break;
            }
            case WrongLength: {
                do len = static_cast<size_t>(rng.range(0, 200)); while (len == sizeof m);
                std::memcpy(buf, &m, sizeof m);
                for (size_t k = sizeof m; k < len; ++k) buf[k] = static_cast<unsigned char>(rng.next());
                break;
            }
            case RandomBytes:
                for (size_t k = 0; k < len; ++k) buf[k] = static_cast<unsigned char>(rng.next());
                break;
            case FieldOutOfRange: {
                switch (rng.range(0, 6)) {
                    case 0: m.amount_cu = -rng.range(1, 1 << 30); break;
                    case 1: m.amount_cu = 100001 + rng.range(0, 1 << 30); break;
                    case 2: m.kind = static_cast<uint8_t>(rng.range(0, 1) ? 0 : rng.range(5, 255)); break;
                    case 3: m.source = static_cast<uint8_t>(rng.range(3, 255)); break;
                    case 4: m.carbs_g = rng.range(0, 1) ? -rng.range(3, 1 << 30) : 1001 + rng.range(0, 1 << 20); break;
                    case 5: m.bg_mgdl = rng.range(0, 1) ? rng.range(-1000, 9) : 1001 + rng.range(0, 1 << 20);
                            if (m.bg_mgdl == -1) m.bg_mgdl = -2;
                            break;
                    case 6: m.reserved = static_cast<uint16_t>(rng.range(1, 65535)); break;
                }
                seal(m.h, MT_COMMAND, 3, sizeof m);
                std::memcpy(buf, &m, sizeof m);
                break;
            }
            case WrongTypeOrVersion: {
                if (rng.range(0, 1)) {
                    static const uint16_t types[] = {MT_HELLO, MT_HEARTBEAT, MT_CGM, MT_QUERY, MT_ACK, MT_STATS, 0, 0x4208, 0xFFFF};
                    seal(m.h, types[rng.range(0, 8)], 3, sizeof m);
                } else {
                    seal(m.h, MT_COMMAND, 3, sizeof m);
                    do m.h.version = static_cast<uint16_t>(rng.next()); while (m.h.version == kWireVersion);
                    m.h.crc = 0;
                    m.h.crc = crc32(&m, sizeof m);
                }
                std::memcpy(buf, &m, sizeof m);
                break;
            }
        }
        const Outcome o = t.send(buf, len);
        mal.n++;
        by_mal[kind].n++;
        if (o.verdict == Verdict::Accept) { mal.through++; by_mal[kind].through++; }
        else { mal.refused++; by_mal[kind].refused++; }
    }

    // ---- report (fits 80 columns) -------------------------------------------------------------
    if (n_doses) {
        std::printf("bg-fuzz: %ld mistyped doses, %zu patient profiles, seed %llu\n", slipped.n, patients.size(),
                    static_cast<unsigned long long>(seed));
        std::printf("  %-38s %7s %8s %8s\n", "entry slip", "doses", "refused", "through");
        for (int s = 0; s < kSlips; ++s)
            std::printf("  %-38s %7ld %8ld %8ld\n", slip_name(s), by_slip[s].n, by_slip[s].refused, by_slip[s].through);
        std::printf("  %-38s %7ld %8ld %8ld\n", "the right doses (control)", intended.n, intended.refused, intended.through);
        std::printf("  refused by rule:");
        const char* sep = " ";
        for (const auto& kv : slip_rules) { std::printf("%s%s %ld", sep, kv.first.c_str(), kv.second); sep = ", "; }
        std::printf("\n");
        if (slipped.through)
            std::printf("  let through: largest %.2f U (%.0fx its right dose), lowest projection %ld mg/dL\n",
                        through_max_cu / 100.0, through_ratio_x10 / 10.0, through_min_proj);
        std::printf("result: %ld of %ld mistyped doses refused, %ld let through; %ld of %ld right doses accepted\n",
                    slipped.refused, slipped.n, slipped.through, intended.through, intended.n);
        if (baseline) {
            std::printf("baseline: the same slips, fixed limits only (projection and calculator check off)\n");
            std::printf("  %-38s %7s %8s %8s\n", "entry slip", "doses", "refused", "through");
            for (int s = 0; s < kSlips; ++s)
                std::printf("  %-38s %7ld %8ld %8ld\n", slip_name(s), base_by_slip[s].n, base_by_slip[s].refused,
                            base_by_slip[s].through);
            std::printf("  let through and projecting under the floor: %ld (under 40 mg/dL: %ld)\n", base_low, base_low40);
            std::printf("baseline result: %ld of %ld refused, %ld let through; bolusguard let through %ld\n", base.refused,
                        base.n, base.through, slipped.through);
        }
    }
    if (n_mal) {
        std::printf("bg-fuzz: %ld malformed command messages, seed %llu\n", mal.n, static_cast<unsigned long long>(seed));
        std::printf("  %-38s %7s %8s %8s\n", "corruption", "msgs", "refused", "through");
        for (int k = 0; k < kMals; ++k)
            std::printf("  %-38s %7ld %8ld %8ld\n", kMalName[k], by_mal[k].n, by_mal[k].refused, by_mal[k].through);
        std::printf("result: %ld of %ld malformed messages refused, %ld let through\n", mal.refused, mal.n, mal.through);
    }
    return mal.through ? 1 : 0;
}
