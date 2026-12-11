// Every reason bolusguard can give, in one list. The numeric values are stable: they appear in
// audit logs, trace events and the hazard table (docs/HAZARDS.md).
#pragma once
#include <cstdint>

namespace bg {

enum class Rule : uint16_t {
    None = 0,
    // message-level
    Malformed = 1,          // failed wire validation
    NoSession = 2,          // command before HELLO, or from an old session
    DuplicateSeq = 3,       // same or older sequence number (retransmit after a link drop)
    Expired = 4,            // command older than cmd_max_age when it arrived
    // delivery state
    DeliveryLocked = 10,    // latched stop, needs clinician acknowledgement
    LowSuspendActive = 11,  // glucose low or predicted low, delivery held
    ControllerLost = 12,    // bolus refused while the controller is not trusted
    BolusInProgress = 13,
    ControllerSuspended = 14,  // bolus while the controller itself has suspended delivery
    // bolus limits
    MaxBolus = 20,
    GlucoseLow = 21,        // latest CGM at or below bolus_min_bg
    CgmStale = 22,          // calculator bolus with no fresh sensor value
    BgInputStale = 23,      // controller used an old glucose value
    BgInputMismatch = 24,   // controller's glucose differs from the sensor's
    IobCap = 25,
    HourlyCap = 26,
    DailyCap = 27,
    ProjectedLow = 28,      // glucose after this bolus would fall below the floor
    CalcDisagrees = 29,     // independent recomputation disagrees with the calculator
    IobMismatch = 30,       // controller's insulin-on-board differs from bolusguard's
    MealBelowThreshold = 31,// uncounted meal bolus with glucose too low to assume the meal covers it
    MealUncountedCap = 32,  // uncounted meal bolus above the cap for meals without a carb count
    PumpRefused = 33,       // the pump driver refused the bolus; nothing was booked
    CrashLoopBolus = 34,    // bolus refused: the controller is crash-looping
    // basal
    MaxBasal = 40,
    ResumeRefused = 41,     // controller asked to resume while bolusguard holds a suspend
    // liveness / hardware (raised by bolusguard itself)
    ControllerSilent = 50,  // heartbeat deadline missed
    ControllerDied = 51,    // connection dropped or replaced
    CrashLoop = 52,
    HoldoverExpired = 53,
    SensorLost = 54,
    MalformedBurst = 55,
    PumpRunaway = 56,       // motor delivered more than was commanded
    PumpUnreachable = 57,
    SupervisorRestarted = 58,
    LowGlucose = 59,
    PredictedLow = 60,
    SuspendTooLong = 61,
    PumpDeadman = 62,       // pump stopped itself: supervisor stopped refreshing it
};

const char* rule_name(Rule r);

}  // namespace bg
