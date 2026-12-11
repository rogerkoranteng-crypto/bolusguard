// Fault-injection scenarios (scenarios/*.scn). One file drives both the in-process simulator
// (tests/sim) and the multi-process end-to-end run (bg-e2e); each process reads the lines that
// concern it. The expectation checker is shared so both harnesses judge the same way.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "audit.h"
#include "policy.h"
#include "rules.h"

namespace bg {

enum class ParserMode : uint8_t { Correct, DropLeadingDecimal, IgnoreComma, DuplicateDigit };
enum class CalcFault : uint8_t { None, StaleBg, IgnoreIob };

enum class ActKind : uint8_t {
    TypeBolus,       // user types text into the manual bolus field
    TypeBasal,       // user types a basal rate
    Bolus,           // controller sends an exact amount (cU)
    CalcBolus,       // controller's calculator: carbs grams
    Suspend,
    Resume,
    Retransmit,      // resend the last command byte-for-byte (link drop and retry)
    Corrupt,         // send n damaged messages
    Hang,            // controller stops heartbeats and commands, stays alive
    Crash,           // controller process dies
    CrashLoop,       // controller dies again right after each of the next n restarts
    PumpOverdeliver, // motor fault: delivers pct% of what it counts
    SensorStop,
    SensorStart,
    KillGuard,       // bolusguard dies; restarted after n ms (wall)
    Ack,             // clinician acknowledges
    DirectPumpWrite, // controller tries to write /dev/pump0 itself
    KillPump,        // the pump driver process dies; restarted after value ms if value > 0
    PumpReservoir,   // set the reservoir to value cU
};

struct Action {
    int32_t minute = 0;  // minutes from the start of the window
    ActKind kind = ActKind::Bolus;
    std::string text;    // typed text for TypeBolus/TypeBasal
    int32_t value = 0;   // cU, carbs, count, pct or ms depending on kind
    int32_t carbs = -1;  // TypeBolus: -1 meal of unknown size, 0 correction, >0 grams
};

enum class ExpKind : uint8_t {
    Veto,            // a veto/reject with rule (optionally at minute)
    NoVeto,          // no veto or reject at all
    MaxVetoes,       // at most n vetoes/rejects
    Alarm,           // alarm with rule
    NoAlarm,         // no alarm with rule
    NoAlarms,
    ModeSeen,        // mode reached at some point
    FinalMode,
    MaxBolusDelivered,  // largest single bolus the motor delivered, cU
    BasalAt,         // basal on (1) / off (0) at minute
    OverdeliveryLe,  // motor delivered minus everything it was asked for, cU
    AcceptsGe,
    PumpWriteDenied, // the controller's direct write to the pump failed
    Accepted,        // a bolus of exactly value cU was accepted (optionally at minute)
    BolusesDelivered,// the motor delivered exactly value boluses
};

struct Expect {
    ExpKind kind;
    Rule rule = Rule::None;
    int32_t minute = -1;
    int32_t value = 0;
    Mode mode = Mode::Running;
    std::string line;  // original text for reports
};

struct Scenario {
    std::string file;
    std::string name;
    std::string title;
    std::string recall;           // the real-world failure this re-creates
    std::string recording;        // data/replay/<recording>.csv
    int32_t start_min = 0;        // window start, minute in the recording
    int32_t length_min = 240;
    bool replay_doses = true;     // replay the recorded boluses and basal changes
    ParserMode parser = ParserMode::Correct;
    char locale_decimal = '.';
    CalcFault calc_fault = CalcFault::None;
    int32_t speed = 600;          // e2e: therapy ms per wall ms
    bool in_sim = true, in_e2e = true;
    std::string policy_overrides; // "key = value" lines applied on top of the patient profile
    std::vector<Action> actions;
    std::vector<Expect> expects;
};

bool load_scenario(const std::string& path, Scenario& out, std::string& err);

// ---- controller-side parsing of typed doses --------------------------------------------------

// Parse what a user typed into a dose field, the way a given (possibly buggy) parser would.
// Returns centi-units, or -1 when the parser rejects the text.
int32_t parse_dose_text(const std::string& text, ParserMode mode, char locale_decimal);

// ---- judging -----------------------------------------------------------------------------------

struct PumpSample {
    int32_t minute;
    int32_t basal_cuh;
    bool running;
};

struct RunRecord {
    std::vector<AuditEvent> events;  // full audit trail, across supervisor restarts
    std::vector<PumpSample> pump;    // sampled at least once per therapy minute
    std::vector<int32_t> bolus_sizes_cu;  // each bolus the motor completed or was stopped in
    std::vector<Mode> modes_seen;
    Mode final_mode = Mode::Starting;
    int64_t final_overdelivery_cu = 0;
    int pump_write_attempts = 0;
    int pump_write_denied = 0;
    int64_t window_start_ms = 0;     // therapy ms of minute 0
};

struct Judgement {
    bool pass = true;
    std::vector<std::string> lines;  // one per expectation: "ok ..." or "FAIL ..."
};

Judgement judge(const Scenario& s, const RunRecord& r, int32_t minute_tolerance);

Rule rule_from_name(const std::string& s);
bool mode_from_name(const std::string& s, Mode& m);

}  // namespace bg
