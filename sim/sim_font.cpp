#include "sim_tela.h"
#include "sim_host_path.h"

#include "utils/font.h"

#include <lvgl.h>
#include <SDL.h>

#include <algorithm>
#include <array>
#include <fstream>
#include <iterator>
#include <vector>

namespace {

bool smoothing = true;
int desktopScale = 0;

#if defined(TELA_DESKTOP_FONTS) && LV_USE_TINY_TTF
struct DesktopFont {
    int logical;
    int pixels;
    int face;
    lv_font_t* font;
};

std::vector<DesktopFont> fonts;
std::array<std::vector<uint8_t>, 4> fontData;
constexpr std::array faces{"Ubuntu-Regular.ttf", "Ubuntu-Bold.ttf", "Ubuntu-Italic.ttf", "Ubuntu-BoldItalic.ttf"};

const std::vector<uint8_t>& faceData(int face) {
    auto& data = fontData[face];
    if (data.empty()) {
        char* base = SDL_GetBasePath();
        if (base) {
            const auto path = Sim::hostPath(base) / "fonts" / faces[face];
            SDL_free(base);
            std::ifstream in(path, std::ios::binary);
            if (in)
                data.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
    }
    return data;
}
#endif

}  // namespace

void SimTela::setFontSmoothing(bool enabled) {
    smoothing = enabled;
}

void SimTela::setDesktopFontScale(int percent) { desktopScale = percent; }

#ifdef TELA_DESKTOP_FONTS
const lv_font_t* UI::desktopFont(int logicalSize, bool bold, bool italic) {
#if LV_USE_TINY_TTF
    if (!desktopScale)
        return nullptr;
    const int size = std::clamp(logicalSize, 1, 200);
    const int pixels = (size * desktopScale + 50) / 100;
    const int face = (bold ? 1 : 0) | (italic ? 2 : 0);
    for (const auto& entry : fonts) {
        const bool same = entry.logical == size && entry.pixels == pixels && entry.face == face;
        if (same)
            return entry.font;
    }
    const auto& data = faceData(face);
    if (data.empty())
        return nullptr;
    auto* font = lv_tiny_ttf_create_data_ex(data.data(), data.size(), pixels, LV_FONT_KERNING_NORMAL, 32);
    if (font) {
        // The bundled bitmaps supply the Material Symbols and any borrowed Unicode glyphs.
        const int scale = desktopScale;
        desktopScale = 0;
        font->fallback = UI::Font::get(size, bold, italic);
        desktopScale = scale;
        fonts.push_back({size, pixels, face, font});
    }
    return font;
#else
    (void)logicalSize;
    (void)bold;
    (void)italic;
    return nullptr;
#endif
}

int UI::desktopFontFace(const lv_font_t* font, int& logicalSize) {
#if LV_USE_TINY_TTF
    for (const auto& entry : fonts) {
        if (entry.font == font) {
            logicalSize = entry.logical;
            return entry.face;
        }
    }
#else
    (void)font;
    (void)logicalSize;
#endif
    return -1;
}
#endif

extern "C" const void* sim_font_get_glyph_bitmap(lv_font_glyph_dsc_t* glyph, lv_draw_buf_t* scratch) {
    const bool grayscale = glyph->format >= LV_FONT_GLYPH_FORMAT_A2 && glyph->format <= LV_FONT_GLYPH_FORMAT_A8;
    if (smoothing || !scratch || !grayscale)
        return lv_font_get_glyph_bitmap(glyph, scratch);

    // LVGL blends bitmap glyphs as A8 masks. Write to its scratch buffer so cached masks stay intact.
    const auto* source = static_cast<const lv_draw_buf_t*>(lv_font_get_glyph_bitmap(glyph, scratch));
    if (!source)
        return nullptr;
    for (uint32_t y = 0; y < glyph->box_h; ++y) {
        const uint8_t* input = source->data + y * source->header.stride;
        uint8_t* output = scratch->data + y * scratch->header.stride;
        for (uint32_t x = 0; x < glyph->box_w; ++x)
            output[x] = input[x] >= 128 ? 255 : 0;
    }
    return scratch;
}
