// Drawing primitives, palette and wording for the console view.
#pragma once
#include <SDL.h>
#include <string>
#include <vector>

#include "audit.h"
#include "typeface.h"
#include "rules.h"

namespace bgc::ui {

// Palette: chart-recorder paper and ink. Colour carries meaning only where it must.
constexpr SDL_Color kPaper{243, 239, 230, 255};
constexpr SDL_Color kPaperDeep{233, 227, 214, 255};
constexpr SDL_Color kInk{29, 36, 51, 255};
constexpr SDL_Color kMuted{112, 105, 94, 255};
constexpr SDL_Color kGrid{218, 209, 192, 255};
constexpr SDL_Color kSage{219, 234, 220, 255};
constexpr SDL_Color kRose{244, 216, 211, 255};
constexpr SDL_Color kRed{176, 38, 30, 255};
constexpr SDL_Color kTeal{38, 104, 110, 255};
constexpr SDL_Color kAmber{168, 98, 0, 255};
constexpr SDL_Color kSlate{58, 88, 136, 255};
constexpr SDL_Color kGreen{44, 104, 62, 255};
constexpr SDL_Color kWhite{255, 255, 255, 255};

void color(SDL_Renderer* r, SDL_Color c);
void fill(SDL_Renderer* r, SDL_Rect rc, SDL_Color c);
void frame(SDL_Renderer* r, SDL_Rect rc, SDL_Color c, int t = 1);
void line(SDL_Renderer* r, float x0, float y0, float x1, float y1, float w, SDL_Color c);  // real width, two triangles
void dashed(SDL_Renderer* r, float x0, float y0, float x1, float y1, float w, SDL_Color c, float on, float off);
void hatch(SDL_Renderer* r, SDL_Rect rc, SDL_Color c, int step);
void triangle(SDL_Renderer* r, SDL_FPoint a, SDL_FPoint b, SDL_FPoint c, SDL_Color col);
std::string units(int32_t cu);
std::string clock_of(int32_t minute_from_origin);
const char* rule_words(bg::Rule r);  // words a clinician reads, not rule identifiers
struct ModeLook {
    const char* word;
    SDL_Color col;
};
ModeLook mode_look(bg::Mode m);
std::vector<std::string> wrap(const Font& f, const std::string& text, int w);  // lines that fit w pixels

}  // namespace bgc::ui
