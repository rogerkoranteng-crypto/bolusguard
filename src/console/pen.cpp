#include "pen.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "supervisor.h"

namespace bgc::ui {

void color(SDL_Renderer* r, SDL_Color c) { SDL_SetRenderDrawColor(r, c.r, c.g, c.b, c.a); }

void fill(SDL_Renderer* r, SDL_Rect rc, SDL_Color c) {
    color(r, c);
    SDL_RenderFillRect(r, &rc);
}

void frame(SDL_Renderer* r, SDL_Rect rc, SDL_Color c, int t) {
    color(r, c);
    for (int i = 0; i < t; ++i) {
        SDL_Rect q{rc.x + i, rc.y + i, rc.w - 2 * i, rc.h - 2 * i};
        SDL_RenderDrawRect(r, &q);
    }
}

// A line of real width, as two triangles.
void line(SDL_Renderer* r, float x0, float y0, float x1, float y1, float w, SDL_Color c) {
    const float dx = x1 - x0, dy = y1 - y0;
    const float len = std::sqrt(dx * dx + dy * dy);
    if (len < 0.01f) return;
    const float nx = -dy / len * w * 0.5f, ny = dx / len * w * 0.5f;
    SDL_Vertex v[4];
    const SDL_Point zero{0, 0};
    (void)zero;
    const float px[4] = {x0 + nx, x0 - nx, x1 - nx, x1 + nx};
    const float py[4] = {y0 + ny, y0 - ny, y1 - ny, y1 + ny};
    for (int i = 0; i < 4; ++i) {
        v[i].position = SDL_FPoint{px[i], py[i]};
        v[i].color = c;
        v[i].tex_coord = SDL_FPoint{0, 0};
    }
    const int idx[6] = {0, 1, 2, 0, 2, 3};
    SDL_RenderGeometry(r, nullptr, v, 4, idx, 6);
}

void dashed(SDL_Renderer* r, float x0, float y0, float x1, float y1, float w, SDL_Color c, float on, float off) {
    const float dx = x1 - x0, dy = y1 - y0;
    const float len = std::sqrt(dx * dx + dy * dy);
    for (float t = 0; t < len; t += on + off) {
        const float a = t / len, b = std::min(t + on, len) / len;
        line(r, x0 + dx * a, y0 + dy * a, x0 + dx * b, y0 + dy * b, w, c);
    }
}

void hatch(SDL_Renderer* r, SDL_Rect rc, SDL_Color c, int step) {
    SDL_RenderSetClipRect(r, &rc);
    for (int x = rc.x - rc.h; x < rc.x + rc.w; x += step)
        line(r, static_cast<float>(x), static_cast<float>(rc.y + rc.h), static_cast<float>(x + rc.h), static_cast<float>(rc.y), 1.4f, c);
    SDL_RenderSetClipRect(r, nullptr);
}

void triangle(SDL_Renderer* r, SDL_FPoint a, SDL_FPoint b, SDL_FPoint c, SDL_Color col) {
    SDL_Vertex v[3] = {{a, col, {0, 0}}, {b, col, {0, 0}}, {c, col, {0, 0}}};
    SDL_RenderGeometry(r, nullptr, v, 3, nullptr, 0);
}

std::string units(int32_t cu) {
    char b[24];
    bg::format_units(cu, b, sizeof b);
    return b;
}

std::string clock_of(int32_t minute_from_origin) {
    char b[16];
    const int m = minute_from_origin < 0 ? 0 : minute_from_origin;
    std::snprintf(b, sizeof b, "%02d:%02d", m / 60, m % 60);
    return b;
}

// Words a clinician reads, not rule identifiers.
const char* rule_words(bg::Rule r) {
    using bg::Rule;
    switch (r) {
        case Rule::Malformed: return "damaged message";
        case Rule::NoSession: return "unknown sender";
        case Rule::DuplicateSeq: return "repeated command";
        case Rule::Expired: return "late command";
        case Rule::DeliveryLocked: return "delivery stopped";
        case Rule::LowSuspendActive: return "low-glucose suspend";
        case Rule::ControllerLost: return "controller not trusted";
        case Rule::BolusInProgress: return "bolus running";
        case Rule::ControllerSuspended: return "controller suspended";
        case Rule::MealBelowThreshold: return "meal needs carb count";
        case Rule::MealUncountedCap: return "uncounted meal limit";
        case Rule::PumpRefused: return "pump refused";
        case Rule::CrashLoopBolus: return "basal only";
        case Rule::MaxBolus: return "single-bolus limit";
        case Rule::GlucoseLow: return "glucose low";
        case Rule::CgmStale: return "no fresh glucose";
        case Rule::BgInputStale: return "old glucose used";
        case Rule::BgInputMismatch: return "glucose mismatch";
        case Rule::IobCap: return "insulin on board limit";
        case Rule::HourlyCap: return "hourly limit";
        case Rule::DailyCap: return "24-hour limit";
        case Rule::ProjectedLow: return "would cause a low";
        case Rule::CalcDisagrees: return "calculation check";
        case Rule::IobMismatch: return "on-board mismatch";
        case Rule::MaxBasal: return "basal limit";
        case Rule::ResumeRefused: return "suspend held";
        case Rule::ControllerSilent: return "controller silent";
        case Rule::ControllerDied: return "controller stopped";
        case Rule::CrashLoop: return "crash loop";
        case Rule::HoldoverExpired: return "holdover ended";
        case Rule::SensorLost: return "sensor lost";
        case Rule::MalformedBurst: return "corrupt messages";
        case Rule::PumpRunaway: return "motor overdelivery";
        case Rule::PumpUnreachable: return "pump not answering";
        case Rule::SupervisorRestarted: return "supervisor restarted";
        case Rule::LowGlucose: return "low glucose";
        case Rule::PredictedLow: return "falling glucose";
        case Rule::SuspendTooLong: return "suspend time limit";
        case Rule::PumpDeadman: return "pump dead-man stop";
        case Rule::None: return "";
    }
    return "";
}

ModeLook mode_look(bg::Mode m) {
    switch (m) {
        case bg::Mode::Running: return {"DELIVERING", kGreen};
        case bg::Mode::LowSuspend: return {"INSULIN SUSPENDED", kAmber};
        case bg::Mode::Holdover: return {"HOLDOVER", kSlate};
        case bg::Mode::Stopped: return {"DELIVERY STOPPED", kRed};
        case bg::Mode::Starting: return {"WAITING", kMuted};
    }
    return {"?", kMuted};
}

// Split text into lines that fit `w` pixels.
std::vector<std::string> wrap(const Font& f, const std::string& text, int w) {
    std::vector<std::string> out;
    std::string cur, word;
    auto flush_word = [&]() {
        if (word.empty()) return;
        const std::string trial = cur.empty() ? word : cur + " " + word;
        if (f.width(trial) <= w || cur.empty()) cur = trial;
        else { out.push_back(cur); cur = word; }
        word.clear();
    };
    for (char ch : text) {
        if (ch == ' ') flush_word();
        else word += ch;
    }
    flush_word();
    if (!cur.empty()) out.push_back(cur);
    return out;
}


}  // namespace bgc::ui
