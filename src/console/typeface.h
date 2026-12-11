// Text for the console: glyphs baked from a TrueType file with stb_truetype into one SDL
// texture per size. No SDL_ttf needed, so the same code runs on QNX Screen and on the host.
#pragma once
#include <SDL.h>
#include <string>

namespace bgc {

class Font {
public:
    bool load(SDL_Renderer* r, const std::string& ttf_path, float px);
    ~Font();
    // Draw with the top of the line box at y. Returns the advance width.
    int draw(SDL_Renderer* r, int x, int y, const std::string& text, SDL_Color c) const;
    int width(const std::string& text) const;
    int line_height() const { return line_h_; }
    int ascent() const { return ascent_; }

private:
    SDL_Texture* tex_ = nullptr;
    void* chars_ = nullptr;  // stbtt_bakedchar[96]
    int atlas_w_ = 0, atlas_h_ = 0;
    int ascent_ = 0, line_h_ = 0;
};

}  // namespace bgc
