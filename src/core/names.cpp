// Printable names for rules, modes and event kinds.
#include "audit.h"
#include "rules.h"

namespace bg {

// ---------------------------------------------------------------------------------------------

const char* rule_name(Rule r) {
    switch (r) {
        case Rule::None: return "NONE";
        case Rule::Malformed: return "MALFORMED";
        case Rule::NoSession: return "NO_SESSION";
        case Rule::DuplicateSeq: return "DUPLICATE_SEQ";
        case Rule::Expired: return "EXPIRED";
        case Rule::DeliveryLocked: return "DELIVERY_LOCKED";
        case Rule::LowSuspendActive: return "LOW_SUSPEND_ACTIVE";
        case Rule::ControllerLost: return "CONTROLLER_LOST";
        case Rule::BolusInProgress: return "BOLUS_IN_PROGRESS";
        case Rule::ControllerSuspended: return "CONTROLLER_SUSPENDED";
        case Rule::MealBelowThreshold: return "MEAL_BELOW_THRESHOLD";
        case Rule::MealUncountedCap: return "MEAL_UNCOUNTED_CAP";
        case Rule::PumpRefused: return "PUMP_REFUSED";
        case Rule::CrashLoopBolus: return "CRASH_LOOP_BOLUS";
        case Rule::MaxBolus: return "MAX_BOLUS";
        case Rule::GlucoseLow: return "GLUCOSE_LOW";
        case Rule::CgmStale: return "CGM_STALE";
        case Rule::BgInputStale: return "BG_INPUT_STALE";
        case Rule::BgInputMismatch: return "BG_INPUT_MISMATCH";
        case Rule::IobCap: return "IOB_CAP";
        case Rule::HourlyCap: return "HOURLY_CAP";
        case Rule::DailyCap: return "DAILY_CAP";
        case Rule::ProjectedLow: return "PROJECTED_LOW";
        case Rule::CalcDisagrees: return "CALC_DISAGREES";
        case Rule::IobMismatch: return "IOB_MISMATCH";
        case Rule::MaxBasal: return "MAX_BASAL";
        case Rule::ResumeRefused: return "RESUME_REFUSED";
        case Rule::ControllerSilent: return "CONTROLLER_SILENT";
        case Rule::ControllerDied: return "CONTROLLER_DIED";
        case Rule::CrashLoop: return "CRASH_LOOP";
        case Rule::HoldoverExpired: return "HOLDOVER_EXPIRED";
        case Rule::SensorLost: return "SENSOR_LOST";
        case Rule::MalformedBurst: return "MALFORMED_BURST";
        case Rule::PumpRunaway: return "PUMP_RUNAWAY";
        case Rule::PumpUnreachable: return "PUMP_UNREACHABLE";
        case Rule::SupervisorRestarted: return "SUPERVISOR_RESTARTED";
        case Rule::LowGlucose: return "LOW_GLUCOSE";
        case Rule::PredictedLow: return "PREDICTED_LOW";
        case Rule::SuspendTooLong: return "SUSPEND_TOO_LONG";
        case Rule::PumpDeadman: return "PUMP_DEADMAN";
    }
    return "UNKNOWN";
}

const char* mode_name(Mode m) {
    switch (m) {
        case Mode::Starting: return "STARTING";
        case Mode::Running: return "RUNNING";
        case Mode::LowSuspend: return "LOW SUSPEND";
        case Mode::Holdover: return "HOLDOVER";
        case Mode::Stopped: return "STOPPED";
    }
    return "?";
}

const char* event_kind_name(EventKind k) {
    switch (k) {
        case EventKind::Accept: return "ACCEPT";
        case EventKind::Veto: return "VETO";
        case EventKind::Reject: return "REJECT";
        case EventKind::Alarm: return "ALARM";
        case EventKind::Clear: return "CLEAR";
        case EventKind::Delivery: return "DELIVERY";
        case EventKind::Info: return "INFO";
    }
    return "?";
}


}  // namespace bg
