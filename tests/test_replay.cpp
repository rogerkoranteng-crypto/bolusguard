#include <cstdio>
#include <string>

#include "replay.h"
#include "scenario.h"
#include "expect.h"

using namespace bg;

TEST(real_recording_loads) {
    Recording r;
    std::string err;
    CHECK(load_recording(std::string(BG_SOURCE_DIR) + "/data/replay/1002_1_20210521.csv", r, err));
    CHECK_EQ(r.rows.size(), 933u);
    CHECK_EQ(r.cgm_at(0), 337);
    CHECK_EQ(r.cgm_at(14), 337);  // 15-minute sensor: last reading holds
    CHECK_EQ(r.basal_at(0), 70);
    int suspends = 0, boluses = 0;
    for (const ReplayRow& row : r.rows) {
        suspends += row.suspend;
        boluses += row.bolus_cu > 0;
    }
    CHECK_EQ(suspends, 2);
    CHECK_EQ(boluses, 19);
}

TEST(replay_rejects_decimals_and_disorder) {
    const std::string path = std::string(BG_SOURCE_DIR) + "/build-test-tmp.csv";
    auto write = [&](const char* body) {
        FILE* f = std::fopen(path.c_str(), "w");
        std::fputs(body, f);
        std::fclose(f);
    };
    Recording r;
    std::string err;
    write("minute,cgm_mgdl,bolus_cu,basal_cuh,suspend\n0,100,0,-1,0\n15,101,0.5,-1,0\n");
    CHECK(!load_recording(path, r, err));
    write("minute,cgm_mgdl,bolus_cu,basal_cuh,suspend\n15,100,0,-1,0\n0,101,0,-1,0\n");
    CHECK(!load_recording(path, r, err));
    std::remove(path.c_str());
}

TEST(every_scenario_file_parses) {
    const char* names[] = {"S21-decimal-slip-as-meal", "S22-pump-driver-restarts", "S19-pump-refuses-bolus", "S20-pump-driver-dies", "S01-decimal-dropped", "S02-comma-locale", "S03-digit-duplicated", "S04-stale-glucose",
                           "S05-iob-not-subtracted", "S06-retransmit", "S07-crash-loop", "S08-motor-overdelivery"};
    for (const char* n : names) {
        Scenario s;
        std::string err;
        const bool ok = load_scenario(std::string(BG_SOURCE_DIR) + "/scenarios/" + n + ".scn", s, err);
        if (!ok) std::printf("    %s\n", err.c_str());
        CHECK(ok);
    }
}
