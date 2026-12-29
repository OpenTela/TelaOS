#include "utils/font.h"
#include "utils/font_file.h"
#include "utils/glyph_fallback.h"
#include "utils/unicode_font.h"

#include "utils/psram_alloc.h"

#include <algorithm>
#include <cstdlib>
#include <initializer_list>
#include <string>
#include <utility>

#if !defined(LVGL_MOCK_ENABLED)
#include <Arduino.h>
#include "font/web_advances.h"
#include "src/misc/lv_text_private.h"
#include <LittleFS.h>

#include "core/sys_paths.h"
#include "esp_heap_caps.h"
#include "utils/log_config.h"
#include "utils/memory_manager.h"

static const char* TAG = "font";
#endif

namespace UI {

namespace {

// The sizes get() draws. 16, 32, 48 and 72 are Ubuntu_*px, in flash; the ones between are files on
// LittleFS, Ubuntu_<px>px.bin (scripts/make_fonts.py, the same list), loaded the first time text of
// the size is drawn.
constexpr int kSizes[] = {12, 14, Font::SMALL, 18, 20, 24, 28, Font::MEDIUM, 36, 40, Font::LARGE, Font::XLARGE};
constexpr int kCount = static_cast<int>(sizeof(kSizes) / sizeof(kSizes[0]));

bool inFlash(int i) {
    const int px = kSizes[i];
    return px == Font::SMALL || px == Font::MEDIUM || px == Font::LARGE || px == Font::XLARGE;
}

// The place in kSizes of the size nearest px, the larger of two as near (22 → 24); flashOnly: of the
// four in flash. No size (0): the default, 16.
int slot(int px, bool flashOnly = false) {
    if (px <= 0) px = Font::SMALL;
    int best = -1;
    for (int i = 0; i < kCount; ++i) {
        if (flashOnly && !inFlash(i)) continue;
        if (best < 0 || std::abs(kSizes[i] - px) <= std::abs(kSizes[best] - px)) best = i;
    }
    return best;
}

// Ubuntu_*px of a size in flash
lv_font_t* flashFont(int i) {
    switch (kSizes[i]) {
        case Font::MEDIUM: return &Ubuntu_32px;
        case Font::LARGE: return &Ubuntu_48px;
        case Font::XLARGE: return &Ubuntu_72px;
        default: return &Ubuntu_16px;
    }
}

// The faces of a size: regular, bold, italic, bold italic — the bits kBold and kItalic
constexpr int kBold = 1;
constexpr int kItalic = 2;
constexpr int kFaces = 4;

// The icon names of Icons.txt, sorted by name as the file is: name → code
P::Array<std::pair<P::String, uint32_t>> s_icons;

#if defined(LVGL_MOCK_ENABLED)
// No files in the mock: stand-ins of the fonts kept as files, so tests see which font the engine
// asks for. A stand-in's line_height is its size, as with the mock's Ubuntu_*px.
lv_font_t s_mock[kCount][kFaces];
const bool s_mockInit = [] {
    for (int i = 0; i < kCount; ++i) {
        for (lv_font_t& f : s_mock[i]) f.line_height = kSizes[i];
    }
    return true;
}();

const lv_font_t* faceFont(int i, int face) { return face == 0 && inFlash(i) ? flashFont(i) : &s_mock[i][face]; }
const lv_font_t* loadedFace(int i, int face) { return faceFont(i, face); }
bool hasFile(int) { return true; }
#else
// A glyph Ubuntu_*px does not have (ä, Ł, Ω, Ґ, №, ≤…) is drawn from UbuntuExt_*px of the
// same size. Set before main(): the launcher takes &Ubuntu_*px directly, not through get().
const bool s_fallbacks = [] {
    Ubuntu_16px.fallback = &UbuntuExt_16px;
    Ubuntu_32px.fallback = &UbuntuExt_32px;
    Ubuntu_48px.fallback = &UbuntuExt_48px;
    Ubuntu_72px.fallback = &UbuntuExt_72px;
    return true;
}();

// The files of a face: Ubuntu_<px>px.bin (a size between the four in flash), UbuntuBold_,
// UbuntuItalic_, UbuntuBoldItalic_
constexpr const char* kFaceFiles[kFaces] = {"Ubuntu", "UbuntuBold", "UbuntuItalic", "UbuntuBoldItalic"};
constexpr uint8_t kIconsTried = 1 << kFaces;

// The fonts of files of a size (by its place in kSizes), each tried once: a file that is not there
// stays nullptr
struct Files {
    lv_font_t* face[kFaces] = {};  // [0]: only for a size between; the four in flash have Ubuntu_*px
    lv_font_t* icons = nullptr;    // Icons_<px>px.bin: of the four in flash at start, the rest with their text
    uint8_t tried = 0;             // 1 << face, kIconsTried
};
Files s_files[kCount];

// A font file takes up to 400 KB of PSRAM: loaded only with room for it and much to spare
constexpr size_t kFilesRoom = 1024 * 1024;

// data/system/fonts/<file> (lv_binfont_create), into PSRAM: fonts stay loaded for good, and DRAM
// is the heap that runs short. Without room there (a board without PSRAM) the file is left out:
// LVGL stops on an allocation that fails.
lv_font_t* loadFont(const P::String& file) {
    if (heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) < kFilesRoom) {
        LOG_W(Log::UI, "font: no room in PSRAM for %s", file.c_str());
        return nullptr;
    }
    const uint32_t start = millis();
    lv_font_t* font = nullptr;
    {
        MemoryManager::InPsram inPsram;
        font = loadBinaryFont(file.c_str());
    }
    if (!font) {
        LOG_W(Log::UI, "font: no " SYS_FONTS "%s (pio run -t uploadfs)", file.c_str());
        return nullptr;
    }
    LOG_I(Log::UI, "font: %s in %u ms", file.c_str(), static_cast<unsigned>(millis() - start));
    return font;
}

P::String fileName(const char* face, int px) {
    return P::String(face) + "_" + std::to_string(px).c_str() + "px.bin";
}

// Icons.txt: a line per icon, "home e9b2"
void loadIconNames() {
    File f = LittleFS.open(SYS_FONTS "Icons.txt", "r");
    if (!f) {
        LOG_W(Log::UI, "font: no " SYS_FONTS "Icons.txt: icons by name show their names");
        return;
    }
    P::String text(f.size(), '\0');
    f.readBytes(&text[0], text.size());
    f.close();
    std::string_view rest(text);
    while (!rest.empty()) {
        const size_t eol = std::min(rest.find('\n'), rest.size());
        const std::string_view line = rest.substr(0, eol);
        rest.remove_prefix(std::min(eol + 1, rest.size()));
        const size_t sp = line.find(' ');
        if (sp == std::string_view::npos) continue;
        uint32_t code = 0;
        for (char c : line.substr(sp + 1)) {
            const int digit = (c >= '0' && c <= '9') ? c - '0'
                            : (c >= 'a' && c <= 'f') ? c - 'a' + 10
                            : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
            if (digit < 0) break;
            code = code * 16 + static_cast<uint32_t>(digit);
        }
        if (code) s_icons.emplace_back(P::String(line.substr(0, sp)), code);
    }
    std::sort(s_icons.begin(), s_icons.end());  // the file is sorted; a hand-edited one may not be
}

lv_font_t* loadIcons(int i) {
    Files& f = s_files[i];
    if (!(f.tried & kIconsTried)) {
        f.tried |= kIconsTried;
        f.icons = loadFont(fileName("Icons", kSizes[i]));
    }
    return f.icons;
}

// The icons behind the text of a size; for a size between whose file is not there, those of the
// nearest size in flash
const lv_font_t* iconsFont(int i) {
    if (const lv_font_t* icons = loadIcons(i)) return icons;
    return inFlash(i) ? nullptr : s_files[slot(kSizes[i], true)].icons;
}

// A face of a size, its file loaded the first time text of the size and face is drawn: the glyphs
// of Ubuntu_*px and UbuntuExt_*px together, the icons of the size behind them. The regular face of
// the four sizes in flash is Ubuntu_*px.
const lv_font_t* faceFont(int i, int face) {
    if (face == 0 && inFlash(i)) return flashFont(i);
    Files& f = s_files[i];
    if (!(f.tried & (1 << face))) {
        f.tried |= 1 << face;
        f.face[face] = loadFont(fileName(kFaceFiles[face], kSizes[i]));
        if (f.face[face]) f.face[face]->fallback = iconsFont(i);
    }
    return f.face[face];
}

const lv_font_t* loadedFace(int i, int face) { return face == 0 && inFlash(i) ? flashFont(i) : s_files[i].face[face]; }
// Whether text of a size draws in it: in flash, loaded, or not tried yet
bool hasFile(int i) { return inFlash(i) || !(s_files[i].tried & 1) || s_files[i].face[0]; }
#endif

}  // namespace

void Font::loadFiles() {
#if !defined(LVGL_MOCK_ENABLED)
    for (int i = 0; i < kCount; ++i) {
        if (!inFlash(i)) continue;  // the sizes between load their icons with their text
        lv_font_t* icons = loadIcons(i);
        if (!icons) continue;
        // Icons hold codes no text font has (their own, ✓ ← ⚙): text → icons → other languages
        lv_font_t* text = flashFont(i);
        if (text->fallback == icons) continue;  // chained already
        icons->fallback = text->fallback;       // UbuntuExt_*px (s_fallbacks)
        text->fallback = icons;
    }
    loadIconNames();
    LOG_I(Log::UI, "font: %u icon names", static_cast<unsigned>(s_icons.size()));
#endif
}

uint32_t Font::iconCode(std::string_view name) {
    const auto it = std::lower_bound(s_icons.begin(), s_icons.end(), name,
                                     [](const std::pair<P::String, uint32_t>& e, std::string_view n) {
                                         return std::string_view(e.first) < n;
                                     });
    return it != s_icons.end() && std::string_view(it->first) == name ? it->second : 0;
}

const lv_font_t* Font::iconFace(int pixels) {
#ifndef LVGL_MOCK_ENABLED
    if (const auto* font = iconsFont(slot(pixels)))
        return font;
#endif
    return get(pixels);
}

int Font::nearest(int requested) {
    const int i = slot(requested);
    return kSizes[hasFile(i) ? i : slot(requested, true)];
}

// Preserve the DOM, bindings and cursor indices. The same mapping is used
// in the width calculation, pair kerning and bitmap lookup. Only one-to-one
// case pairs are supported, independent of the host's locale.
uint32_t Font::caseGlyph(uint32_t cp, TextCase mode) {
    if (mode == TextCase::None)
        return cp;
    const bool upper = mode == TextCase::Upper;
    const uint32_t base = upper ? cp - 32 : cp;
    const bool regularCasePair = (base >= 'A' && base <= 'Z') || (base >= 0xc0 && base <= 0xde &&
        base != 0xd7) || (base >= 0x410 && base <= 0x42f);
    if (regularCasePair)
        return upper ? base : cp + 32;
    if (upper && cp >= 0x450 && cp <= 0x45f)
        return cp - 80;
    if (!upper && cp >= 0x400 && cp <= 0x40f)
        return cp + 80;
    if (upper && cp == 0xff)
        return 0x178;
    if (!upper && cp == 0x178)
        return 0xff;
    return cp;
}

#ifndef LVGL_MOCK_ENABLED
namespace {
bool exact(const lv_font_t* font, uint32_t cp, lv_font_glyph_dsc_t* out) {
    return cp && lv_font_get_glyph_dsc(font, out, cp, 0) && !out->is_placeholder;
}

struct GlyphView : lv_font_t {
    TextCase mode;
    bool substitute;
};

bool viewGlyph(const lv_font_t* font, lv_font_glyph_dsc_t* out, uint32_t cp, uint32_t next) {
    const auto& view = *static_cast<const GlyphView*>(font);
    const auto* original = font->fallback;
    if (view.mode != TextCase::None) {
        const auto mapped = Font::caseGlyph(cp, view.mode);
        const auto following = Font::caseGlyph(next, view.mode);
        const bool hasMappedGlyph = (mapped != cp || following != next) &&
            lv_font_get_glyph_dsc(original, out, mapped, following) && !out->is_placeholder;
        if (hasMappedGlyph) {
            out->gid.index = mapped;
            return true;
        }
    }
    // Leave unchanged pairs to LVGL's regular fallback chain.
    if (!view.substitute || cp < 0xa0)
        return false;
    // Spacing characters have no ink. Some outline fonts return an
    // empty bitmap that LVGL would draw as a placeholder.
    const bool spaceLike = cp == 0xa0 || cp == 0x202f || cp == 0x3000 || (cp >= 0x2000 && cp <= 0x200a);
    if (spaceLike) {
        *out = {};
        const auto space = lv_font_get_glyph_width(original, ' ', 0);
        out->adv_w = cp == 0x202f ? std::max<int>(1, (space + 1) / 2) : space;
        if (cp == 0x3000)
            out->adv_w = Font::sizeOf(original);
        return true;
    }
    const auto alt = glyphAlternative(cp);
    const bool selector = (cp >= 0xfe00 && cp <= 0xfe0f) || (cp >= 0xe0100 && cp <= 0xe01ef);
    const bool invisible = (cp >= 0x200b && cp <= 0x200f) || cp == 0x2060 || cp == 0xfeff;
    if (selector || invisible) {
        *out = {};
        return true;
    }
    // The default face already covers Russian. Avoid two font walks on
    // the common UI path when there is no substitution to try.
    if (!alt.icon && !alt.symbol && cp >= 0x410 && cp <= 0x44f)
        return false;
    lv_font_glyph_dsc_t probe{};
    if (exact(original, cp, &probe))
        return false;
    uint32_t replacement = alt.icon ? Font::iconCode(alt.icon) : 0;
    if (!exact(original, replacement, out)) {
        replacement = alt.symbol;
        if (!exact(original, replacement, out))
            return UnicodeFont::describe(original, cp, out);
    }
    // LVGL writes the adapter into resolved_font after this call. Store the
    // code point, not a mutable "last glyph" shared by layout and drawing.
    out->gid.index = replacement;
    return true;
}

const void* substituteBitmap(lv_font_glyph_dsc_t* glyph, lv_draw_buf_t* scratch) {
    const auto* original = glyph->resolved_font->fallback;
    const auto cp = glyph->gid.index;
    if (cp & UnicodeFont::bitmapFlag)
        return UnicodeFont::bitmap(*glyph, scratch);
    if (!exact(original, cp, glyph))
        return nullptr;
    // Restore the owning font for both bitmap lookup and cache release.
    return lv_font_get_glyph_bitmap(glyph, scratch);
}
}  // namespace
#endif

const lv_font_t* Font::withSubstitutions(const lv_font_t* font, bool enabled) {
    return styled(font, font, TextCase::Inherit, enabled);
}

const lv_font_t* Font::styled(const lv_font_t* face, const lv_font_t* parent, TextCase mode, int glyphFallback) {
#ifndef LVGL_MOCK_ENABLED
    if (!face)
        return nullptr;
    const auto* inherited = parent && parent->get_glyph_dsc == viewGlyph ? static_cast<const GlyphView*>(parent) : nullptr;
    if (mode == TextCase::Inherit)
        mode = inherited ? inherited->mode : TextCase::None;
    const bool enabled = glyphFallback < 0 ? inherited && inherited->substitute : glyphFallback != 0;
    if (face->get_glyph_dsc == viewGlyph)
        face = face->fallback;
    if (mode == TextCase::None && !enabled)
        return face;
    const bool reuseFace = inherited && inherited->fallback == face && inherited->mode == mode &&
        inherited->substitute == enabled;
    if (reuseFace)
        return inherited;
    // One stable address per combination. Never stack adapters on adapters.
    static P::Map<std::pair<uintptr_t, int>, GlyphView> views;
    const int flags = static_cast<int>(mode) * 2 + enabled;
    auto [it, added] = views.try_emplace(std::make_pair(reinterpret_cast<uintptr_t>(face), flags));
    auto& view = it->second;
    if (added) {
        static_cast<lv_font_t&>(view) = *face;
        view.mode = mode;
        view.substitute = enabled;
        view.fallback = face;
        view.get_glyph_dsc = viewGlyph;
        view.get_glyph_bitmap = substituteBitmap;
        view.release_glyph = nullptr;
    }
    return &view;
#else
    (void)parent;
    (void)mode;
    (void)glyphFallback;
    return face;
#endif
}

namespace {
// LittleFS carries the common web sizes through 32 px. Larger text keeps its
// requested size in Ubuntu. A missing file never prevents the page from opening.
struct WebFace {
    lv_font_t* font = nullptr;
    bool tried = false;
};
constexpr int kWebPx[] = {12, 13, 14, 16, 18, 20, 24, 28, 32};
constexpr int kWebSizes = sizeof(kWebPx) / sizeof(kWebPx[0]);
constexpr int kWebFamilies = static_cast<int>(FontFamily::Inherit) - 1;
WebFace webFaces[kWebFamilies][kWebSizes][kFaces];

const lv_font_t* webFont(FontFamily family, int px, int face) {
    const auto* pos = std::lower_bound(kWebPx, kWebPx + kWebSizes, px);
    const int i = static_cast<int>(pos - kWebPx);
    const int index = static_cast<int>(family) - 1;
    if (index < 0 || index >= kWebFamilies || i >= kWebSizes)
        return nullptr;
    auto& entry = webFaces[index][i][face];
    if (!entry.tried) {
        entry.tried = true;
#ifdef LVGL_MOCK_ENABLED
        static lv_font_t mock[kWebFamilies][kWebSizes][kFaces];
        entry.font = &mock[index][i][face];
        entry.font->line_height = kWebPx[i];
#else
        constexpr const char* names[] = {"WebSerif", "WebSans", "WebMono", "WebDejaVu"};
        constexpr const char* styles[] = {"Regular", "Bold", "Italic", "BoldItalic"};
        const auto name = P::String(names[index]) + styles[face];
        entry.font = loadFont(fileName(name.c_str(), kWebPx[i]));
        if (entry.font)
            entry.font->fallback = Font::get(kWebPx[i], face & kBold, face & kItalic);
#endif
    }
    return entry.font;
}
}  // namespace

const lv_font_t* Font::get(int size, bool bold, bool italic, FontFamily family) {
    // Both renderers use Liberation Sans for the two unbundled oblique faces.
    if (family == FontFamily::DejaVu && italic)
        family = FontFamily::Sans;
#ifdef TELA_DESKTOP_FONTS
    const auto* font = desktopFont(size > 0 ? size : SMALL, bold, italic, family);
    if (font)
        return font;
#endif
    // The nearest size; without its file, the nearest of the four in flash. Of a size, the face
    // asked for; without its file, the nearest there is: bold italic, bold, italic, regular.
    const int want = (bold ? kBold : 0) | (italic ? kItalic : 0);
    if (family != FontFamily::Ubuntu) {
        const auto* web = webFont(family, size == 13 ? 13 : kSizes[slot(size)], want);
        if (web)
            return web;
    }
    for (const int i : {slot(size), slot(size, true)}) {
        for (const int face : {want, want & kBold, want & kItalic, 0}) {
            if (const lv_font_t* f = faceFont(i, face)) return f;
        }
    }
    return &Ubuntu_16px;  // not reached: the sizes in flash are always there
}

const lv_font_t* Font::defaultFont() {
    return get(SMALL);
}

namespace {
// The face of a font get() gives, kBold and kItalic; -1 for any other font or none
int faceOf(const lv_font_t* font, int& size, FontFamily* family = nullptr, int* pixels = nullptr) {
    if (!font) return -1;
#ifndef LVGL_MOCK_ENABLED
    if (font->get_glyph_dsc == viewGlyph)
        font = font->fallback;
#endif
#ifdef TELA_DESKTOP_FONTS
    FontFamily found = FontFamily::Ubuntu;
    const int desktop = desktopFontFace(font, size, found, pixels);
    if (desktop >= 0) {
        if (family)
            *family = found;
        return desktop;
    }
#endif
    for (int i = 0; i < kCount; ++i) {
        for (int face = 0; face < kFaces; ++face) {
            if (font == loadedFace(i, face)) {
                size = kSizes[i];
                return face;
            }
        }
    }
    for (int f = 0; f < kWebFamilies; ++f) {
        for (int i = 0; i < kWebSizes; ++i) {
            for (int face = 0; face < kFaces; ++face) {
                if (webFaces[f][i][face].font == font) {
                    if (family)
                        *family = static_cast<FontFamily>(f + 1);
                    size = kWebPx[i];
                    return face;
                }
            }
        }
    }
    return -1;
}
}  // namespace

int Font::wordAdjustment(const lv_font_t* font, const char* text, int& remainder, int gap) {
#ifndef LVGL_MOCK_ENABLED
    FontFamily family = FontFamily::Ubuntu;
    int size = 0, pixels = 0;
    const int face = faceOf(font, size, &family, &pixels);
    if (face < 0 || family == FontFamily::Ubuntu)
        return 0;
    const int index = (static_cast<int>(family) - 1) * 4 + face;
    const bool unknownFace = index >= static_cast<int>(sizeof(kWebFaceIndex) / sizeof(kWebFaceIndex[0]));
    if (unknownFace)
        return 0;
    const auto& widths = kWebAdvances[kWebFaceIndex[index]];
    const int em = pixels ? pixels : size;
    constexpr int units = 2048;
    int delta = remainder;
    // A flex gap is rounded at every word. Carry its fractional
    // advance too, using the original Verdana space for its substitute.
    if (gap) {
        const int space = family == FontFamily::DejaVu ? 720 : widths[0];
        delta += space * em - gap * units;
    }
    const auto mode = font->get_glyph_dsc == viewGlyph ? static_cast<const GlyphView*>(font)->mode : TextCase::None;
    uint32_t i = 0;
    while (text[i]) {
        const auto cp = caseGlyph(lv_text_encoded_next(text, &i), mode);
        int slot;
        if (cp >= 32 && cp < 127)
            slot = cp - 32;
        else if (cp >= 160 && cp < 256)
            slot = 95 + cp - 160;
        else if (cp >= 0x400 && cp < 0x460)
            slot = 191 + cp - 0x400;
        else
            continue;
        if (!widths[slot])
            continue;
        // Correct rounding only. LVGL still applies kerning and draws the original text.
        const int advance = widths[slot] * em;
        delta += advance - ((advance + units / 2) / units) * units;
    }
    const int rounded = delta >= 0 ? (delta + units / 2) / units : -((-delta + units / 2 - 1) / units);
    remainder = delta - rounded * units;
    return rounded;
#else
    (void)font;
    (void)text;
    (void)remainder;
    (void)gap;
    return 0;
#endif
}

FontFamily Font::familyOf(const lv_font_t* font) {
    FontFamily family = FontFamily::Ubuntu;
    int size = 0;
    faceOf(font, size, &family);
    return family;
}

int Font::sizeOf(const lv_font_t* font) {
    int size = SMALL;
    faceOf(font, size);
    return size;
}

bool Font::isBold(const lv_font_t* font) {
    int size = 0;
    const int face = faceOf(font, size);
    return face >= 0 && (face & kBold);
}

bool Font::isItalic(const lv_font_t* font) {
    int size = 0;
    const int face = faceOf(font, size);
    return face >= 0 && (face & kItalic);
}

} // namespace UI
