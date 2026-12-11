#include <string>

#include "recall_board.h"
#include "sim.h"
#include "expect.h"

using namespace bg;

namespace {

// Load a scenario and run it in the simulator, the way bg-sim --check does.
bool run(const char* name, Scenario& sc, SimResult& out) {
    const std::string root = BG_SOURCE_DIR;
    std::string err;
    Recording rec;
    Policy pol;
    if (!load_scenario(root + "/scenarios/" + name + ".scn", sc, err)) return false;
    if (!load_recording(root + "/data/replay/" + sc.recording + ".csv", rec, err)) return false;
    if (!policy_for(root + "/data/profiles/" + sc.recording + ".prof", sc, pol, err)) return false;
    SimOptions o;
    o.speed = sc.speed;
    o.controller.isf_mgdl_per_u = pol.isf_mgdl_per_u;
    o.controller.icr_g_per_u = pol.icr_g_per_u;
    o.controller.target_mgdl = pol.target_mgdl;
    o.controller.dia_min = pol.dia_min;
    o.controller.peak_min = pol.peak_min;
    out = run_sim(sc, rec, pol, o);
    return true;
}

}  // namespace

TEST(recall_number_is_read_from_the_recall_line) {
    CHECK(recall_number("FDA Z-0591-2024 (Class I, Omnipod 5 App): ...") == "Z-0591-2024");
    CHECK(recall_number("FDA Z-0798-03 (Deltec Cozmo pump)") == "Z-0798-03");
    CHECK(recall_number("FDA Z-2164-2020 / Z-2165-2020 (Class II)") == "Z-2164-2020");
    CHECK(recall_number("Design probe: a dead pump driver must stop delivery").empty());
    CHECK(recall_number("MAUDE 3004464228-2023-32320").empty());
}

TEST(board_counts_the_decimal_recall_with_its_one_safe_pass) {
    Scenario sc;
    SimResult r;
    CHECK(run("S01-decimal-dropped", sc, r));
    const std::vector<WrongCommand> w = wrong_commands(sc, r.record);
    CHECK_EQ(w.size(), 3u);
    if (w.size() == 3) {
        CHECK_EQ(w[0].sent, 200);
        CHECK_EQ(w[0].meant, 20);
        CHECK_EQ(w[2].sent, 500);
    }
    const BoardRow row = score_recall(sc, r.record, 5);
    CHECK(row.recall == "Z-0591-2024");
    CHECK(row.clause == "(b)(3)(iv)");
    CHECK_EQ(row.wrong, 3);
    CHECK_EQ(row.refused, 2);
    CHECK_EQ(row.through, 1);
}

TEST(board_counts_a_retransmit_as_one_wrong_command_refused) {
    Scenario sc;
    SimResult r;
    CHECK(run("S06-retransmit", sc, r));
    const BoardRow row = score_recall(sc, r.record, 5);
    CHECK_EQ(row.wrong, 1);
    CHECK_EQ(row.refused, 1);
    CHECK(row.clause == "(b)(4)");
    CHECK(!row.verdicts.empty() && row.verdicts[0] == "repeat DUPLICATE_SEQ");
}

TEST(board_reports_delivery_for_the_crash_loop_and_motor_recalls) {
    Scenario sc;
    SimResult r;
    CHECK(run("S07-crash-loop", sc, r));
    BoardRow row = score_recall(sc, r.record, 5);
    CHECK_EQ(row.wrong, 0);
    CHECK(row.delivery.find("CRASH_LOOP alarm") == 0);
    CHECK(row.delivery.find("1 bolus held") != std::string::npos);
    Scenario sc8;
    SimResult r8;
    CHECK(run("S08-motor-overdelivery", sc8, r8));
    row = score_recall(sc8, r8.record, 5);
    CHECK(row.clause == "(b)(1)(ii)");
    CHECK(row.delivery.find("pump STOPPED") == 0);
}

TEST(iob_recall_does_not_count_the_bolus_that_was_right_by_accident) {
    Scenario sc;
    SimResult r;
    CHECK(run("S05-iob-not-subtracted", sc, r));
    const std::vector<WrongCommand> w = wrong_commands(sc, r.record);
    CHECK_EQ(w.size(), 1u);  // minute 10 had nothing on board, so leaving IOB out changed nothing
    if (!w.empty()) CHECK_EQ(w[0].minute, 70);
}
