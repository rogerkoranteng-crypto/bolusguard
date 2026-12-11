// The clinician console view: a chart-recorder strip of glucose and insulin with every
// decision bolusguard made written beside it in plain sentences.
#pragma once
#include <SDL.h>
#include <string>
#include <vector>

#include "audit.h"
#include "typeface.h"

namespace bgc {

struct Sample {
    int32_t minute;      // therapy minute (absolute)
    int32_t cgm_mgdl;    // -1 if none
    int32_t iob_cu;
    int32_t basal_cuh;   // what the pump runs
    uint8_t mode;        // bg::Mode
};

struct ViewData {
    std::vector<Sample> samples;
    std::vector<bg::AuditEvent> events;
    bg::StatusSnapshot status{};
    bool have_status = false;
    bool connected = true;
    int32_t origin_min = 0;   // minute shown as 00:00
    int32_t now_min = 0;
    std::string patient;      // recording name, shown small
    std::string controller_line;
};

struct Fonts {
    Font small, body, bold, label, big, huge;
    bool load(SDL_Renderer* r, const std::string& dir);
};

// Hit area for the acknowledge button, filled in by render().
struct Hits {
    SDL_Rect ack{0, 0, 0, 0};
};

void render(SDL_Renderer* r, const Fonts& f, const ViewData& d, int w, int h, Hits& hits);

}  // namespace bgc
