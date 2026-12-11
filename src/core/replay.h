// Recorded pump-patient data (data/replay/*.csv, see data/DATA.md). Integers only.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace bg {

struct ReplayRow {
    int32_t minute;
    int32_t cgm_mgdl;
    int32_t bolus_cu;   // 0 when none
    int32_t basal_cuh;  // -1 when no change
    bool suspend;
};

struct Recording {
    std::string name;
    std::vector<ReplayRow> rows;

    // Latest row at or before `minute` (-1 when none).
    int index_at(int32_t minute) const;
    // CGM at or before `minute` (the reading a 15-minute sensor would be showing), -1 if none.
    int32_t cgm_at(int32_t minute, int32_t* sample_minute = nullptr) const;
    // Basal rate in force at `minute` according to the record (-1 if none set yet).
    int32_t basal_at(int32_t minute) const;
};

bool load_recording(const std::string& path, Recording& out, std::string& err);

}  // namespace bg
