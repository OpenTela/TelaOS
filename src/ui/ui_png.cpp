#include "ui/ui_png.h"

#ifndef LVGL_MOCK_ENABLED
#include "utils/psram_alloc.h"
#include "lvgl.h"
#define LODEPNG_NO_COMPILE_CPP
#include "../../lib/lvgl/src/libs/lodepng/lodepng.h"

// Use only the fixed-output DEFLATE reader from the same stb as JPEG.
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_ZLIB
#define STBI_SUPPORT_ZLIB
#define STBI_NO_STDIO
#define STBI_NO_SIMD
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_NO_FAILURE_STRINGS
#include "../../lib/stb/stb_image.h"

namespace UI {
namespace {
// LodePNG allocates exactly the scanline size before calling inflate. Its
// growable reader reserves extra space even for the final partial run, which
// can grow a 3 MB allocation by another 50%. Keep the original bounds here.
unsigned inflateRows(unsigned char** out, size_t* size, const unsigned char* input, size_t length,
                     const LodePNGDecompressSettings* settings) {
    if (!*out)  // ancillary chunk without a known size
        return lodepng_inflate(out, size, input, length, settings);
    const auto bytes = *static_cast<const size_t*>(settings->custom_context);
    // stb's public wrapper keeps both Huffman tables on the caller's stack.
    auto reader = P::create<stbi__zbuf>();
    if (!reader)
        return 83;
    reader->zbuffer = const_cast<unsigned char*>(input);
    reader->zbuffer_end = reader->zbuffer + length;
    if (!stbi__do_zlib(reader.get(), reinterpret_cast<char*>(*out), static_cast<int>(bytes), 0, 0))
        return 91;
    *size = reader->zout - reader->zout_start;
    return *size == bytes ? 0 : 91;
}
}  // namespace

lv_draw_buf_t* decodeLargeRgba(const lv_image_dsc_t& image) {
    const auto* data = image.data;
    LodePNGState state;
    lodepng_state_init(&state);
    unsigned width = 0, height = 0;
    const auto invalid = lodepng_inspect(&width, &height, &state, data, image.data_size);
    const auto& png = state.info_png;
    const bool rgba = png.color.colortype == LCT_RGBA && png.color.bitdepth == 8;
    const bool bounded = width <= 2048 && height <= 2048 && width * height <= 768 * 1024;
    if (invalid || !bounded || !rgba || png.interlace_method) {
        lodepng_state_cleanup(&state);
        return nullptr;
    }
    const size_t bytes = (width * 4 + 1) * height;
    state.decoder.zlibsettings.max_output_size = bytes;
    state.decoder.zlibsettings.custom_context = &bytes;
    state.decoder.zlibsettings.custom_inflate = inflateRows;
    unsigned w = 0, h = 0;
    unsigned char* output = nullptr;
    const auto error = lodepng_decode(&output, &w, &h, &state, data, image.data_size);
    lodepng_state_cleanup(&state);
    // LVGL's bundled LodePNG returns a draw buffer, with red and blue reversed.
    auto* buf = reinterpret_cast<lv_draw_buf_t*>(output);
    if (!buf)
        return nullptr;
    if (error || w != width || h != height) {
        lv_draw_buf_destroy(buf);
        return nullptr;
    }
    return buf;
}
}  // namespace UI
#endif
