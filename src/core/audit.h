// Audit records and the status snapshot. These are both the in-memory audit ring and the reply
// payload the console receives over MsgSend, so they are fixed-layout.
#pragma once
#include <cstdint>

namespace bg {

enum class EventKind : uint16_t {
    Accept = 1,    // command passed every rule
    Veto = 2,      // valid command refused by a rule
    Reject = 3,    // not a valid command (malformed, duplicate, expired, wrong session)
    Alarm = 4,     // bolusguard raised an alarm
    Clear = 5,     // alarm condition ended
    Delivery = 6,  // bolusguard itself changed delivery (suspend, resume, stop)
    Info = 7,
};

enum class Severity : uint8_t { Info = 0, Caution = 1, Warning = 2, Critical = 3 };

enum class Mode : uint8_t { Starting = 0, Running = 1, LowSuspend = 2, Holdover = 3, Stopped = 4 };

enum AlarmBits : uint32_t {
    AL_SENSOR_LOST = 1u << 0,
    AL_CONTROLLER_LOST = 1u << 1,
    AL_CRASH_LOOP = 1u << 2,
    AL_STOPPED = 1u << 3,
    AL_LOW_GLUCOSE = 1u << 4,
    AL_SUSPEND_LONG = 1u << 5,
    AL_PUMP_FAULT = 1u << 6,
};

struct AuditEvent {
    uint32_t id;
    uint16_t kind;      // EventKind
    uint16_t rule;      // Rule
    int64_t therapy_ms;
    int64_t wall_ms;
    int32_t a;          // usually the dose or rate in question (cU or cU/h)
    int32_t b;          // usually the limit or reference value
    int32_t c;          // CGM at the time, mg/dL (-1 unknown)
    uint8_t mode;       // Mode after the event
    uint8_t severity;   // Severity
    uint16_t cmd_kind;  // CmdKind of the command judged, 0 when not about a command
    char text[88];
};
static_assert(sizeof(AuditEvent) == 128, "audit event layout");

enum StatusFlags : uint8_t {
    SF_CONTROLLER_OK = 1u << 0,
    SF_SENSOR_FRESH = 1u << 1,
    SF_SUSPENDED_LOW = 1u << 2,
    SF_LATCHED = 1u << 3,
    SF_CONTROLLER_SUSPEND = 1u << 4,
    SF_BOLUS_ACTIVE = 1u << 5,
};

struct StatusSnapshot {
    int64_t therapy_ms;
    int64_t wall_ms;
    int64_t cgm_time_ms;          // -1 if none yet
    int64_t delivered_total_mu;   // as last reported by the pump
    int64_t commanded_total_mu;   // what bolusguard has authorised
    int32_t cgm_mgdl;             // -1 if none yet
    int32_t predicted_mgdl;       // -1 if not enough data
    int32_t iob_cu;
    int32_t prescribed_basal_cuh; // last basal the controller asked for and bolusguard accepted
    int32_t effective_basal_cuh;  // what the pump is told to run now
    int32_t holdover_left_min;    // -1 when not in holdover
    uint32_t alarms;              // AlarmBits
    uint32_t last_event_id;
    uint32_t controller_session;
    uint16_t restarts_in_window;
    uint8_t mode;                 // Mode
    uint8_t flags;                // StatusFlags
    int64_t started_wall_ms;      // when this supervisor instance started (changes on restart)
};
static_assert(sizeof(StatusSnapshot) == 88, "status layout");

struct QueryReplyHeader {
    StatusSnapshot status;
    uint32_t count;
    uint32_t reserved;
};

const char* mode_name(Mode m);
const char* event_kind_name(EventKind k);

}  // namespace bg
