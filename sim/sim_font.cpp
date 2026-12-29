#include "sim_tela.h"
#include "sim_host_path.h"
#include "sim_heap.h"

#include "utils/font.h"

#include <lvgl.h>
#include <SDL.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <fstream>
#include <new>
#include <memory>
#include <vector>

#if LV_USE_TINY_TTF
extern "C" void sim_ttf_configure(lv_font_t* font, bool web);
#endif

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
struct FontData {
    std::unique_ptr<uint8_t[]> bytes;
    size_t size = 0;
};
constexpr std::array families{"Ubuntu", "LiberationSerif", "LiberationSans", "LiberationMono", "DejaVuSans"};
std::array<FontData, families.size() * 4> fontData;
constexpr std::array styles{"-Regular.ttf", "-Bold.ttf", "-Italic.ttf", "-BoldItalic.ttf"};

const FontData& faceData(int face) {
    auto& data = fontData[face];
    if (data.bytes)
        return data;

    // Desktop-only assets, shared by every pixel size. The LVGL faces and
    // glyph caches are still allocated by the renderer outside this scope.
    SimHeap::Host host;
    char* base = SDL_GetBasePath();
    if (!base)
        return data;
    const auto name = std::string(families[face / 4]) + styles[face % 4];
    const auto path = Sim::hostPath(base) / "fonts" / name;
    SDL_free(base);
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    const std::streamoff length = in.tellg();
    if (length <= 0)
        return data;
    std::unique_ptr<uint8_t[]> bytes(new (std::nothrow) uint8_t[length]);
    in.seekg(0);
    const bool readFailed = !bytes || !in.read(reinterpret_cast<char*>(bytes.get()), length);
    if (readFailed)
        return data;
    data.bytes = std::move(bytes);
    data.size = length;
    size_t total = 0;
    for (const auto& file : fontData)
        total += file.size;
    std::fprintf(stderr, "[sim] desktop TTF: %s, %zu bytes on host in total\n", name.c_str(), total);
    return data;
}
#endif

}  // namespace

void SimTela::setFontSmoothing(bool enabled) {
    smoothing = enabled;
}

void SimTela::setDesktopFontScale(int percent) { desktopScale = percent; }

#ifdef TELA_DESKTOP_FONTS
namespace UI {
#if TELA_DESKTOP_FONTS == 1
// The simulator can also render a PR base with the Ubuntu-only font API.
enum class FontFamily { Ubuntu, Inherit };
#endif

int desktopFontScale() { return desktopScale ? desktopScale : 100; }

const lv_font_t* desktopFont(int logicalSize, bool bold, bool italic, FontFamily family) {
#if LV_USE_TINY_TTF
    if (!desktopScale || family == FontFamily::Inherit)
        return nullptr;
    const int size = std::clamp(logicalSize, 1, 200);
    const int pixels = (size * desktopScale + 50) / 100;
    const int face = static_cast<int>(family) * 4 + ((bold ? 1 : 0) | (italic ? 2 : 0));
    for (const auto& entry : fonts) {
        const bool same = entry.logical == size && entry.pixels == pixels && entry.face == face;
        if (same)
            return entry.font;
    }
    const auto& data = faceData(face);
    if (!data.bytes)
        return nullptr;
    auto* font = lv_tiny_ttf_create_data_ex(data.bytes.get(), data.size, pixels, LV_FONT_KERNING_NORMAL, 32);
    if (font) {
        sim_ttf_configure(font, family != FontFamily::Ubuntu);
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
    (void)family;
    return nullptr;
#endif
}

int desktopFontFace(const lv_font_t* font, int& logicalSize, FontFamily& family, int* pixels) {
#if LV_USE_TINY_TTF
    for (const auto& entry : fonts) {
        if (entry.font == font) {
            logicalSize = entry.logical;
            if (pixels)
                *pixels = entry.pixels;
            family = static_cast<FontFamily>(entry.face / 4);
            return entry.face % 4;
        }
    }
#else
    (void)font;
    (void)family;
    (void)logicalSize;
    (void)pixels;
#endif
    return -1;
}

#if TELA_DESKTOP_FONTS == 1
const lv_font_t* desktopFont(int logicalSize, bool bold, bool italic) {
    return desktopFont(logicalSize, bold, italic, FontFamily::Ubuntu);
}

int desktopFontFace(const lv_font_t* font, int& logicalSize) {
    FontFamily family = FontFamily::Ubuntu;
    return desktopFontFace(font, logicalSize, family, nullptr);
}
#endif
}  // namespace UI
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
