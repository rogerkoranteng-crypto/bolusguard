#include <cstring>
#include <sstream>
#include <string>

#include "next_step.h"
#include "expect.h"

using namespace bg;

namespace {

AuditEvent event(EventKind k, Rule r, int32_t a = 300, int32_t b = 150, int32_t c = 94) {
    AuditEvent e{};
    e.kind = static_cast<uint16_t>(k);
    e.rule = static_cast<uint16_t>(r);
    e.a = a;
    e.b = b;
    e.c = c;
    std::snprintf(e.text, sizeof e.text, "Refused 3 U meal bolus: above 1.5 U at 94 mg/dL without a carb count");
    return e;
}

bool listed(Rule r) {
    for (size_t i = 0; i < kEveryRuleCount; ++i)
        if (kEveryRule[i] == r) return true;
    return false;
}

}  // namespace

TEST(every_named_rule_is_in_the_next_step_list) {
    int named = 0;
    for (int v = 1; v < 256; ++v) {
        const Rule r = static_cast<Rule>(v);
        if (std::strcmp(rule_name(r), "UNKNOWN") == 0) continue;
        ++named;
        if (!listed(r)) std::printf("    rule %d %s has no next step entry\n", v, rule_name(r));
        CHECK(listed(r));
    }
    CHECK_EQ(static_cast<size_t>(named), kEveryRuleCount);
}

TEST(every_refusal_and_alarm_says_what_to_do_next) {
    for (size_t i = 0; i < kEveryRuleCount; ++i) {
        for (EventKind k : {EventKind::Veto, EventKind::Reject, EventKind::Alarm}) {
            for (int32_t b : {0, 150}) {
                const std::string s = next_step(event(k, kEveryRule[i], 300, b));
                if (s.empty()) std::printf("    %s: no next step\n", rule_name(kEveryRule[i]));
                CHECK(!s.empty());
                CHECK(s.size() <= 2 * kPumpScreenCols);
                CHECK(s[0] >= 'A' && s[0] <= 'Z');  // an instruction, starting with a capital
            }
        }
    }
}

TEST(accepted_commands_need_no_next_step) {
    CHECK(next_step(event(EventKind::Accept, Rule::None)).empty());
    CHECK(next_step(event(EventKind::Info, Rule::PumpUnreachable)).empty());
    CHECK(next_step(event(EventKind::Clear, Rule::SensorLost)).empty());
}

TEST(uncounted_meal_refusal_asks_for_the_carbs) {
    CHECK(next_step(event(EventKind::Veto, Rule::MealUncountedCap, 300, 150)) ==
          "Enter the carbs to continue, or take 1.5 U or less");
    CHECK(next_step(event(EventKind::Veto, Rule::MealBelowThreshold, 300, 80)) == "Enter the carbs to continue");
    CHECK(next_step(event(EventKind::Veto, Rule::MaxBolus, 1100, 1000)) ==
          "Check the amount you typed; 10 U is the most per bolus");
}

TEST(pump_screen_keeps_every_word_inside_the_frame) {
    for (size_t i = 0; i < kEveryRuleCount; ++i) {
        const AuditEvent e = event(EventKind::Veto, kEveryRule[i]);
        const std::string scr = pump_screen(e, 30);
        std::istringstream in(scr);
        std::string line, inside;
        int rows = 0;
        while (std::getline(in, line)) {
            CHECK_EQ(line.size(), kPumpScreenCols + 4);
            inside += line.substr(1, line.size() - 2) + " ";
            ++rows;
        }
        CHECK(rows <= 12);  // fits a small pump display
        CHECK(inside.find("NEXT >") != std::string::npos);
        std::istringstream words(next_step(e));
        std::string w;
        while (words >> w) CHECK(inside.find(w) != std::string::npos);
    }
}
