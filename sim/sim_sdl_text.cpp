#include "sim_sdl_text.h"

#include "utils/font.h"
#include "src/misc/lv_text_private.h"

namespace Sim {

void drawHostText(SDL_Renderer* renderer, const std::string& value, int x, int baseline, int right, SDL_Color color) {
    const auto* font = &Ubuntu_16px;
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    lv_draw_buf_t* scratch = nullptr;
    for (uint32_t pos = 0; pos < value.size() && x < right;) {
        const auto letter = lv_text_encoded_next(value.c_str(), &pos);
        lv_font_glyph_dsc_t glyph{};
        if (!lv_font_get_glyph_dsc(font, &glyph, letter, 0))
            continue;
        if (glyph.resolved_font && glyph.box_w && glyph.box_h) {
            auto* resized = lv_draw_buf_reshape(scratch, LV_COLOR_FORMAT_A8, glyph.box_w, glyph.box_h, LV_STRIDE_AUTO);
            if (!resized) {
                if (scratch)
                    lv_draw_buf_destroy(scratch);
                resized = lv_draw_buf_create(glyph.box_w, glyph.box_h, LV_COLOR_FORMAT_A8, LV_STRIDE_AUTO);
            }
            scratch = resized;
            if (!scratch) {
                lv_font_glyph_release_draw_data(&glyph);
                break;
            }
            const auto* bitmap = static_cast<const lv_draw_buf_t*>(lv_font_get_glyph_bitmap(&glyph, scratch));
            if (bitmap) {
                for (int row = 0; row < glyph.box_h; ++row) {
                    const auto* pixels = bitmap->data + row * bitmap->header.stride;
                    for (int col = 0; col < glyph.box_w && x + glyph.ofs_x + col < right; ++col) {
                        if (!pixels[col])
                            continue;
                        SDL_SetRenderDrawColor(renderer, color.r, color.g, color.b, pixels[col]);
                        SDL_RenderDrawPoint(renderer, x + glyph.ofs_x + col, baseline - glyph.box_h - glyph.ofs_y + row);
                    }
                }
            }
            lv_font_glyph_release_draw_data(&glyph);
        }
        x += glyph.adv_w;
    }
    if (scratch)
        lv_draw_buf_destroy(scratch);
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
}

}  // namespace Sim
