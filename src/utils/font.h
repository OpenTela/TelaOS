/**
 * font.h - Centralized font management for UI engine
 */

#pragma once

#include "lvgl.h"

#include <cstdint>
#include <string_view>

// External font declarations (defined in font/*.c files). Not const, as they are defined there:
// UI::Font sets their fallback, and a write to an object declared const may be dropped
extern "C" {
    extern lv_font_t Ubuntu_16px;
    extern lv_font_t Ubuntu_32px;
    extern lv_font_t Ubuntu_48px;
    extern lv_font_t Ubuntu_72px;
    // The other languages of the same face, the fallback of the font of the same size
    // (scripts/make_fonts.py)
    extern const lv_font_t UbuntuExt_16px;
    extern const lv_font_t UbuntuExt_32px;
    extern const lv_font_t UbuntuExt_48px;
    extern const lv_font_t UbuntuExt_72px;
}

namespace UI {

enum class TextCase : uint8_t { None, Upper, Lower, Inherit };
enum class FontFamily : uint8_t { Ubuntu, Serif, Sans, Mono, DejaVu, Inherit };

#ifdef TELAOS_SIM
#define TELA_DESKTOP_FONTS 1
int desktopFontScale();
const lv_font_t* desktopFont(int logicalSize, bool bold, bool italic, FontFamily family);
int desktopFontFace(const lv_font_t* font, int& logicalSize, FontFamily& family, int* pixels);
#endif

class Font {
public:
    static constexpr int SMALL = 16;
    static constexpr int MEDIUM = 32;
    static constexpr int LARGE = 48;
    static constexpr int XLARGE = 72;
    
    // The size get() draws for a requested one: the nearest of 12, 14, 16, 18, 20, 24, 28, 32, 36,
    // 40, 48 and 72, the larger of two as near (22 → 24)
    static int nearest(int requested);
    static uint32_t caseGlyph(uint32_t cp, TextCase mode);
    // The font of the nearest size. 16, 32, 48 and 72 are in flash; the sizes between, the bold,
    // italic and bold italic faces and the icons are files on LittleFS, each loaded the first time
    // it is asked for. Without the file of a size, the nearest size in flash; without the file of a
    // face, the nearest face there is: bold italic, bold, italic, regular.
    static const lv_font_t* get(int size = SMALL, bool bold = false, bool italic = false,
                                FontFamily family = FontFamily::Ubuntu);
    // Whole pixels to add after this word, retaining the fractional part for the next one.
    static int wordAdjustment(const lv_font_t* font, const char* text, int& remainder, int gap);
    static FontFamily familyOf(const lv_font_t* font);
    // A view of the same font. Does not modify the source face or the text.
    static const lv_font_t* withSubstitutions(const lv_font_t* font, bool enabled = true);
    // Resolve both settings in one view when a child changes its face.
    static const lv_font_t* styled(const lv_font_t* face, const lv_font_t* parent,
                                   TextCase mode = TextCase::Inherit, int glyphFallback = -1);
    static const lv_font_t* defaultFont();
    // The size of a font get() gives (12 … 72), bold or not; SMALL for any other font or none
    static int sizeOf(const lv_font_t* font);
    // Whether a font get() gives is bold (bold italic too), italic (bold italic too)
    static bool isBold(const lv_font_t* font);
    static bool isItalic(const lv_font_t* font);

    // The fonts kept as files on LittleFS, data/system/fonts/ (scripts/make_fonts.py): the icon
    // font of each size in flash goes between Ubuntu_*px and UbuntuExt_*px, its names into
    // iconCode(). Once, after LittleFS is mounted; a file that is not there leaves its glyphs out.
    // The other files wait until get() asks for their size.
    static void loadFiles();
    // The code of an icon by its Material Symbols name ("home"); 0 if there is no such icon
    static uint32_t iconCode(std::string_view name);
    // Standalone Material Symbols are sized in physical pixels.
    static const lv_font_t* iconFace(int pixels);

private:
    Font() = delete;
};

} // namespace UI

// Legacy access
namespace Font {
    inline const lv_font_t* get(int size, bool bold = false, bool italic = false) {
        return UI::Font::get(size, bold, italic);
    }
}
