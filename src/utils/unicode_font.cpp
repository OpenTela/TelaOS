// A single 16-pixel source shared by all faces and sizes. See scripts/make_unicode_font.py.
#include "utils/unicode_font.h"

#ifndef LVGL_MOCK_ENABLED
#include "core/sys_paths.h"
#include "utils/font.h"
#include "utils/psram_alloc.h"
#include "utils/raw_deflate.h"
#include <algorithm>
#include <array>
#include <string_view>

namespace UI::UnicodeFont {
namespace {
struct Glyph {
    uint32_t code = 0;
    uint8_t bytes = 0;
    bool mark = false;
    std::array<uint8_t, 32> bits{};
};

constexpr uint32_t kPageSize = 64;
constexpr uint32_t kPageCount = 0x20000 / kPageSize;
constexpr uint32_t kDataOffset = 4 + 4 * (kPageCount + 1);
using Page = std::array<uint8_t, kPageSize * (1 + 32)>;

uint32_t little32(const uint8_t* p) {
    return p[0] | (p[1] << 8) | (p[2] << 16) | (uint32_t(p[3]) << 24);
}

// Only the UI thread reads the file. Keep a small cache of unscaled bitmaps
// across redraws. Layout descriptors retain the code point, never a cache slot.
struct Cache {
    lv_fs_file_t file{};
    std::array<Glyph, 97> glyphs{};
    Page page{};
    uint32_t loaded = kPageCount;
    unsigned half = 0;
    bool open = false;

    bool read(uint32_t offset, void* dest, uint32_t size) {
        uint32_t got = 0;
        if (lv_fs_seek(&file, offset, LV_FS_SEEK_SET) != LV_FS_RES_OK)
            return false;
        return lv_fs_read(&file, dest, size, &got) == LV_FS_RES_OK && got == size;
    }

    bool init() {
        const auto result = lv_fs_open(&file, SYS_LVGL_PREFIX SYS_FONTS "Unicode.bin", LV_FS_MODE_RD);
        if (result != LV_FS_RES_OK)
            return false;
        std::array<char, 4> magic{};
        open = read(0, magic.data(), 4) && std::string_view(magic.data(), 4) == "TLF2";
        if (!open)
            lv_fs_close(&file);
        return open;
    }

    ~Cache() {
        if (open)
            lv_fs_close(&file);
    }

    bool loadPage(uint32_t number) {
        if (loaded == number)
            return true;
        // The extra end offset lets us read only the requested stream.
        std::array<uint8_t, 8> entry{};
        if (!read(4 + number * 4, entry.data(), entry.size()))
            return false;
        const auto start = little32(entry.data());
        const auto end = little32(entry.data() + 4);
        const bool valid = start >= kDataOffset && end > start && end - start <= page.size();
        if (!valid)
            return false;
        auto input = P::create<Page>();
        if (!input || !read(start, input->data(), end - start))
            return false;

        // A failed decode may already have overwritten the previous page.
        loaded = kPageCount;
        const int length = Deflate::decode(input->data(), end - start, page.data(), page.size());
        if (length < static_cast<int>(kPageSize))
            return false;
        unsigned units = 0;
        for (unsigned i = 0; i < kPageSize; ++i) {
            const unsigned width = page[i] & 127;
            if (width > 2 || page[i] == 128)
                return false;
            units += width;
        }
        if (kPageSize + units * 16 != static_cast<unsigned>(length))
            return false;
        half = units * 8;
        loaded = number;
        return true;
    }

    bool load(uint32_t cp, Glyph& g) {
        if (!loadPage(cp / kPageSize))
            return false;
        const auto slot = cp % kPageSize;
        const auto tag = page[slot];
        if (!tag)
            return false;
        unsigned offset = kPageSize;
        for (unsigned i = 0; i < slot; ++i)
            offset += (page[i] & 127) * 8;
        g.bytes = tag & 127;
        g.mark = (tag & 128) != 0;
        // The two byte planes contain even and odd bytes respectively.
        // Reassemble only the requested glyph, not the entire page.
        for (int i = 0; i < g.bytes * 8; ++i) {
            g.bits[2 * i] = page[offset + i];
            g.bits[2 * i + 1] = page[half + offset + i];
        }
        return true;
    }
};

const Glyph* lookup(uint32_t cp) {
    if (cp >= 0x20000)
        return nullptr;
    static const auto cache = []() -> P::Ptr<Cache> {
        auto result = P::create<Cache>();
        if (!result || !result->init())
            return nullptr;
        return result;
    }();
    if (!cache)
        return nullptr;
    auto& glyph = cache->glyphs[cp % cache->glyphs.size()];
    if (glyph.code != cp) {
        glyph.code = cp;
        glyph.bytes = 0;
        cache->load(cp, glyph);
    }
    return glyph.bytes ? &glyph : nullptr;
}

// Area coverage preserves thin strokes at 12-14 px. Work in integer
// coordinates so the same mask is produced on the watch and in the simulator.
uint8_t coverage(const Glyph& g, int x, int y, int width, int height) {
    const int columns = 8 * g.bytes;
    const int left = x * columns, top = y * 16;
    int area = 0;
    for (int j = top / height; j * height < top + 16; ++j) {
        const int h = std::min(top + 16, (j + 1) * height) - std::max(top, j * height);
        for (int i = left / width; i * width < left + columns; ++i) {
            if (g.bits[j * g.bytes + i / 8] & (128 >> (i % 8))) {
                const int w = std::min(left + columns, (i + 1) * width) - std::max(left, i * width);
                area += h * w;
            }
        }
    }
    return static_cast<uint8_t>((area * 255 + 8 * columns) / (16 * columns));
}
}  // namespace

bool describe(const lv_font_t* face, uint32_t cp, lv_font_glyph_dsc_t* out) {
    const auto* glyph = lookup(cp);
    if (!glyph)
        return false;
    int px = Font::sizeOf(face);
#ifdef TELA_DESKTOP_FONTS
    int logical = 0;
    FontFamily family = FontFamily::Ubuntu;
    desktopFontFace(face, logical, family, &px);
#endif
    px = std::clamp(px, 1, std::max<int>(1, face->line_height));
    *out = {};
    out->adv_w = out->box_w = (px * glyph->bytes + 1) / 2;
    out->box_h = px;
    if (glyph->mark) {
        out->adv_w = 0;
        out->ofs_x = -static_cast<int>(out->box_w);
    }
    out->ofs_y = (face->line_height - px) / 2 - face->base_line;
    out->format = LV_FONT_GLYPH_FORMAT_A8;
    out->gid.index = cp | bitmapFlag;
    return true;
}

const void* bitmap(const lv_font_glyph_dsc_t& glyph, lv_draw_buf_t* scratch) {
    const auto* source = lookup(glyph.gid.index & ~bitmapFlag);
    if (!source || !scratch)
        return nullptr;
    for (int y = 0; y < glyph.box_h; ++y) {
        auto* row = scratch->data + y * scratch->header.stride;
        for (int x = 0; x < glyph.box_w; ++x)
            row[x] = coverage(*source, x, y, glyph.box_w, glyph.box_h);
    }
    return scratch;
}
}  // namespace UI::UnicodeFont
#endif
