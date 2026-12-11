// The pump screen's half of a refusal: what the person holding the pump should do next.
//
// bolusguard's audit text says why ("Refused 3 U meal bolus: above 1.5 U at 94 mg/dL without a carb
// count"). That is written for the audit trail. The pump screen also needs one plain instruction
// ("Enter the carbs to continue, or take 1.5 U or less"), and it needs one for every rule, because
// a refusal with no way forward is the kind of refusal that gets a supervisor switched off.
#pragma once
#include <cstddef>
#include <string>

#include "audit.h"
#include "rules.h"
#include "scenario.h"

namespace bg {

// Every rule bolusguard can name (Rule::None excluded), in numeric order. The unit tests walk it.
extern const Rule kEveryRule[];
extern const size_t kEveryRuleCount;

// The next action for this event, using its dose (a), limit or reference (b) and glucose (c)
// where a number helps. Empty for accepted commands and for information-only events.
std::string next_step(const AuditEvent& e);

// Text area of the pump screen, in characters. next_step() is written to fit in two lines of it.
constexpr size_t kPumpScreenCols = 36;

// The pump screen for one refusal or alarm: a framed block with the event, the reason and the
// NEXT line, wrapped to kPumpScreenCols. `minute` is the therapy minute shown in the top row.
std::string pump_screen(const AuditEvent& e, int minute);

// Every refusal and alarm of a run as pump screens (appended to `out` when it is not null), and the
// count of how many carried a next step. bg-e2e --screen and bg-sim --screen print both.
struct ScreenTally {
    int refusals = 0, refusals_with_next = 0;
    int alarms = 0, alarms_with_next = 0;
};
ScreenTally pump_screens(const RunRecord& r, std::string* out);

}  // namespace bg
