// TinyTTF keeps the face and its cmap lookup private. Compile the vendored
// implementation here to reuse both without duplicating the TTF parser.
#include "src/libs/tiny_ttf/lv_tiny_ttf.c"

#if LV_USE_TINY_TTF
static bool sim_glyph_dsc(const lv_font_t* font, lv_font_glyph_dsc_t* out, uint32_t cp, uint32_t next) {
    // A missing glyph aborts TinyTTF's cache create callback. LVGL then
    // reports the same error as for an allocation failure. Let fallback
    // handle that case before cache insertion. Keep TinyTTF's controls.
    if (cp >= 0x7f && cp != 0xf8ff && cp != 0x200c) {
        ttf_font_desc_t* face = (ttf_font_desc_t*)font->dsc;
        if (!stbtt_FindGlyphIndex(&face->info, (int)cp))
            return false;
    }
    return ttf_get_glyph_dsc_cb(font, out, cp, next);
}

// Snap x-height and cap height to the pixel grid without changing
// horizontal advances, baseline or descenders. Work in font units.
typedef struct {
    int lower, upper;
    float x_height, cap_height;
} web_grid_t;

static bool web_grid(const ttf_font_desc_t* face, web_grid_t* grid) {
    const stbtt_fontinfo* info = &face->info;
    const bool heights = stbtt_GetCodepointBox(info, 'x', NULL, NULL, NULL, &grid->lower) &&
                         stbtt_GetCodepointBox(info, 'H', NULL, NULL, NULL, &grid->upper);
    if (!heights || grid->lower <= 0 || grid->upper <= grid->lower)
        return false;
    const float x = grid->lower * face->scale;
    // At larger sizes the outlines already have ample resolution.
    if (x < 1 || x > 12)
        return false;
    grid->x_height = roundf(x) / face->scale;
    grid->cap_height = roundf(grid->upper * face->scale) / face->scale;
    return grid->cap_height > grid->x_height;
}

static int16_t fit_y(int y, const web_grid_t* grid) {
    if (y <= 0)
        return y;
    if (y <= grid->lower)
        return (int16_t)lroundf(y * grid->x_height / grid->lower);
    if (y >= grid->upper)
        return (int16_t)(y + lroundf(grid->cap_height) - grid->upper);
    const float mix = (float)(y - grid->lower) / (grid->upper - grid->lower);
    return (int16_t)lroundf(grid->x_height + mix * (grid->cap_height - grid->x_height));
}

static bool web_bitmap(void* entry, void* data) {
    tiny_ttf_cache_data_t* node = entry;
    ttf_font_desc_t* face = data;
    const stbtt_fontinfo* info = &face->info;
    const float scale = face->scale;
    web_grid_t grid;
    if (!web_grid(face, &grid))
        return false;

    int x1, y1, x2, y2;
    stbtt_GetGlyphBitmapBox(info, node->glyph_index, scale, scale, &x1, &y1, &x2, &y2);
    // TinyTTF already reserves a row below the outline. Add one
    // above as well, so snapping up cannot clip an accent.
    --y1;
    const int w = x2 - x1 + 1, h = y2 - y1 + 1;
    lv_draw_buf_t* buf = lv_draw_buf_create_ex(font_draw_buf_handlers, w, h, LV_COLOR_FORMAT_A8, LV_STRIDE_AUTO);
    if (!buf)
        return false;
    lv_draw_buf_clear(buf, NULL);
    stbtt_vertex* shape = NULL;
    const int count = stbtt_GetGlyphShape(info, node->glyph_index, &shape);
    for (int i = 0; i < count; ++i) {
        stbtt_vertex* v = &shape[i];
        v->y = fit_y(v->y, &grid);
        if (v->type == STBTT_vcurve || v->type == STBTT_vcubic)
            v->cy = fit_y(v->cy, &grid);
        if (v->type == STBTT_vcubic)
            v->cy1 = fit_y(v->cy1, &grid);
    }
    if (count <= 0 && !stbtt_IsGlyphEmpty(info, node->glyph_index)) {
        lv_draw_buf_destroy(buf);
        return false;
    }
    if (count > 0) {
        stbtt__bitmap target = {w, h, buf->header.stride, buf->data};
        stbtt_Rasterize(&target, 0.35f, shape, count, scale, scale, 0, 0, x1, y1, 1, info->userdata);
    }
    stbtt_FreeShape(info, shape);
    node->draw_buf = buf;
    return true;
}

static bool web_glyph_dsc(const lv_font_t* font, lv_font_glyph_dsc_t* out, uint32_t cp, uint32_t next) {
    if (!sim_glyph_dsc(font, out, cp, next))
        return false;
    // stbtt_GetGlyphBitmapBox returns an exclusive bottom. TinyTTF
    // allocates an extra row below it. Include that row in the offset
    // so LVGL places the top at baseline + y1, as in the bitmap fonts.
    if (out->box_h)
        --out->ofs_y;
    return true;
}

static bool fitted_glyph_dsc(const lv_font_t* font, lv_font_glyph_dsc_t* out, uint32_t cp, uint32_t next) {
    if (!web_glyph_dsc(font, out, cp, next))
        return false;
    if (out->box_h)
        ++out->box_h;
    return true;
}

void sim_ttf_configure(lv_font_t* font, bool web) {
    font->get_glyph_dsc = web ? web_glyph_dsc : sim_glyph_dsc;
    if (!web)
        return;

    const ttf_font_desc_t* face = (const ttf_font_desc_t*)font->dsc;
    web_grid_t grid;
    if (face->draw_data_cache && web_grid(face, &grid)) {
        // Fit each outline only on cache misses. Keep TinyTTF's ownership
        // and release callbacks, including when a glyph is evicted.
        lv_cache_set_create_cb(face->draw_data_cache, web_bitmap, NULL);
        font->get_glyph_dsc = fitted_glyph_dsc;
    }

    // Use the same hhea rounding as browser_line() in scripts/make_fonts.py.
    // TinyTTF truncates the sum and puts the entire gap below the baseline.
    int ascent, descent, gap;
    stbtt_GetFontVMetrics(&face->info, &ascent, &descent, &gap);
    ascent = (int)(ascent * face->scale + 0.5f);
    descent = (int)(-descent * face->scale + 0.5f);
    gap = (int)(gap * face->scale + 0.5f);
    font->base_line = descent + gap - gap / 2;
    font->line_height = ascent + descent + gap;
}
#endif
