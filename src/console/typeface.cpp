#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

#include "typeface.h"

#include <cmath>
#include <fstream>
#include <vector>

namespace bgc {

bool Font::load(SDL_Renderer* r, const std::string& path, float px) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::vector<unsigned char> ttf((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    atlas_w_ = 1024;
    atlas_h_ = px > 40 ? 512 : 256;
    std::vector<unsigned char> mono(static_cast<size_t>(atlas_w_ * atlas_h_));
    auto* cd = new stbtt_bakedchar[96];
    if (stbtt_BakeFontBitmap(ttf.data(), 0, px, mono.data(), atlas_w_, atlas_h_, 32, 96, cd) <= 0) {
        delete[] cd;
        return false;
    }
    chars_ = cd;
    stbtt_fontinfo info;
    stbtt_InitFont(&info, ttf.data(), 0);
    int asc, desc, gap;
    stbtt_GetFontVMetrics(&info, &asc, &desc, &gap);
    const float scale = stbtt_ScaleForPixelHeight(&info, px);
    ascent_ = static_cast<int>(std::lround(asc * scale));
    line_h_ = static_cast<int>(std::lround((asc - desc + gap) * scale));

    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, atlas_w_, atlas_h_, 32, SDL_PIXELFORMAT_ARGB8888);
    if (!s) return false;
    auto* px32 = static_cast<Uint32*>(s->pixels);
    for (int y = 0; y < atlas_h_; ++y)
        for (int x = 0; x < atlas_w_; ++x)
            px32[y * (s->pitch / 4) + x] = (static_cast<Uint32>(mono[static_cast<size_t>(y * atlas_w_ + x)]) << 24) | 0x00FFFFFFu;
    tex_ = SDL_CreateTextureFromSurface(r, s);
    SDL_FreeSurface(s);
    if (!tex_) return false;
    SDL_SetTextureBlendMode(tex_, SDL_BLENDMODE_BLEND);
    return true;
}

Font::~Font() {
    if (tex_) SDL_DestroyTexture(tex_);
    delete[] static_cast<stbtt_bakedchar*>(chars_);
}

int Font::draw(SDL_Renderer* r, int x, int y, const std::string& text, SDL_Color c) const {
    if (!tex_) return 0;
    SDL_SetTextureColorMod(tex_, c.r, c.g, c.b);
    SDL_SetTextureAlphaMod(tex_, c.a);
    float fx = static_cast<float>(x), fy = static_cast<float>(y + ascent_);
    for (unsigned char ch : text) {
        if (ch < 32 || ch >= 128) ch = '?';
        stbtt_aligned_quad q;
        stbtt_GetBakedQuad(static_cast<stbtt_bakedchar*>(chars_), atlas_w_, atlas_h_, ch - 32, &fx, &fy, &q, 1);
        SDL_Rect src{static_cast<int>(q.s0 * atlas_w_), static_cast<int>(q.t0 * atlas_h_),
                     static_cast<int>((q.s1 - q.s0) * atlas_w_), static_cast<int>((q.t1 - q.t0) * atlas_h_)};
        SDL_Rect dst{static_cast<int>(q.x0), static_cast<int>(q.y0), static_cast<int>(q.x1 - q.x0), static_cast<int>(q.y1 - q.y0)};
        SDL_RenderCopy(r, tex_, &src, &dst);
    }
    return static_cast<int>(fx) - x;
}

int Font::width(const std::string& text) const {
    if (!chars_) return 0;
    float fx = 0, fy = 0;
    for (unsigned char ch : text) {
        if (ch < 32 || ch >= 128) ch = '?';
        stbtt_aligned_quad q;
        stbtt_GetBakedQuad(static_cast<stbtt_bakedchar*>(chars_), atlas_w_, atlas_h_, ch - 32, &fx, &fy, &q, 1);
    }
    return static_cast<int>(fx);
}

}  // namespace bgc
