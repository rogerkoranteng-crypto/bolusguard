// The recall board: for each scenario that re-creates an FDA recall, which commands the faulty
// controller got wrong, and what bolusguard did with each of them in that run.
//
// "Wrong" is worked out from the scenario file, not from the verdicts: a typed dose is wrong when the
// recalled parser reads it differently from a correct one; a calculated dose is wrong when the
// recalled calculator fault was active for it (old glucose, insulin on board left out, or no current
// sensor value); a retransmitted command is wrong by definition. Then each wrong command is matched to
// the verdict bolusguard gave it in the run's audit trail. Crash loops and motor faults are not doses,
// so their row says what happened to delivery instead.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "scenario.h"

namespace bg {

struct WrongCommand {
    int32_t minute = 0;
    uint16_t cmd_kind = 0;     // CmdKind of the command sent
    int32_t sent = 0;          // cU or cU/h as the faulty controller sent it
    int32_t meant = -1;        // what a correct controller would have sent, -1 when not known
    bool retransmit = false;
    std::string how;           // "\".3\" read as 3 U", "glucose 45 min old", ...
};

// The wrong commands a scenario's faulty controller sends. `r` is used only to tell whether insulin
// was on board when an IOB-ignoring calculator ran (an accepted bolus earlier in the run).
std::vector<WrongCommand> wrong_commands(const Scenario& sc, const RunRecord& r);

struct BoardRow {
    std::string recall;        // "Z-0591-2024"; empty when the scenario names no recall number
    bool same_class = false;   // the scenario applies the recall's defect class, not the recall itself
    std::string clause;        // 21 CFR 880.5730 paragraph the scenario speaks to
    int wrong = 0, refused = 0, through = 0;
    std::vector<std::string> verdicts;  // one per wrong command: "3 U PROJECTED_LOW", "2 U let through at 169 mg/dL"
    std::string delivery;      // crash loop / motor fault rows: what happened to delivery
};

// Recall number from a scenario's `recall` line: the first "Z-dddd-dd[dd]".
std::string recall_number(const std::string& recall_line);

BoardRow score_recall(const Scenario& sc, const RunRecord& r, int32_t minute_tolerance);

// One line for logs: "board Z-0591-2024 S01-decimal-dropped wrong 3 refused 2 through 1 (b)(3)(iv) | ..."
std::string board_line(const Scenario& sc, const BoardRow& row);

}  // namespace bg
