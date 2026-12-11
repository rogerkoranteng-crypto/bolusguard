#include "scenario.h"
#include "expect.h"

using namespace bg;

TEST(careful_parser_reads_or_refuses) {
    CHECK_EQ(parse_dose_text("0.3", ParserMode::Correct, '.'), 30);
    CHECK_EQ(parse_dose_text(".3", ParserMode::Correct, '.'), 30);
    CHECK_EQ(parse_dose_text("2.6", ParserMode::Correct, '.'), 260);
    CHECK_EQ(parse_dose_text("12", ParserMode::Correct, '.'), 1200);
    CHECK_EQ(parse_dose_text("1.25", ParserMode::Correct, '.'), 125);
    CHECK_EQ(parse_dose_text("0,1", ParserMode::Correct, ','), 10);
    CHECK_EQ(parse_dose_text("0,1", ParserMode::Correct, '.'), -1);  // wrong separator: ask again
    CHECK_EQ(parse_dose_text("1.234", ParserMode::Correct, '.'), -1);
    CHECK_EQ(parse_dose_text("1..2", ParserMode::Correct, '.'), -1);
    CHECK_EQ(parse_dose_text(".", ParserMode::Correct, '.'), -1);
    CHECK_EQ(parse_dose_text("", ParserMode::Correct, '.'), -1);
    CHECK_EQ(parse_dose_text("-1", ParserMode::Correct, '.'), -1);
    CHECK_EQ(parse_dose_text("1e1", ParserMode::Correct, '.'), -1);
}

TEST(recalled_defects_reproduce_the_reported_errors) {
    // Z-0591-2024: ".3" recorded without its decimal point; MAUDE: ".2 ... gave her 20 units"
    CHECK_EQ(parse_dose_text(".3", ParserMode::DropLeadingDecimal, '.'), 300);
    CHECK_EQ(parse_dose_text(".2", ParserMode::DropLeadingDecimal, '.'), 200);
    CHECK_EQ(parse_dose_text("0.3", ParserMode::DropLeadingDecimal, '.'), 30);
    // Z-2016-2025: "0.1 unit recognized as 1 unit"; MAUDE: "1.1 UNITS ... CHANGES IT TO 11 UNITS"
    CHECK_EQ(parse_dose_text("0,1", ParserMode::IgnoreComma, ','), 100);
    CHECK_EQ(parse_dose_text("1,1", ParserMode::IgnoreComma, ','), 1100);
    CHECK_EQ(parse_dose_text("2", ParserMode::IgnoreComma, ','), 200);
    // Z-0132-2026: single digit duplicated
    CHECK_EQ(parse_dose_text("2", ParserMode::DuplicateDigit, '.'), 2200);
    CHECK_EQ(parse_dose_text("2.5", ParserMode::DuplicateDigit, '.'), 250);
}
