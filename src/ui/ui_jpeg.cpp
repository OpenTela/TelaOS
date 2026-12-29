#include "ui/ui_jpeg.h"

#ifndef TELA_SUPPORT_JPEG
#define TELA_SUPPORT_JPEG 1
#endif

#if TELA_SUPPORT_JPEG && !defined(LVGL_MOCK_ENABLED)
#include "utils/psram_alloc.h"
#include <algorithm>
#include <cstring>

#ifndef TELA_PROGRESSIVE_JPEG
#define TELA_PROGRESSIVE_JPEG 1
#endif

#if TELA_PROGRESSIVE_JPEG
// stb_image at nothings/stb@21866938dc8288aec83f31bb02e655a0d3847cd7.
// Only the JPEG decoder. Its intermediate planes and tables belong in PSRAM.
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_SIMD
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_NO_FAILURE_STRINGS
#define STBI_MAX_DIMENSIONS 4096
#define STBI_MALLOC(n) heap_caps_malloc((n), MALLOC_CAP_SPIRAM)
#define STBI_REALLOC(p, n) heap_caps_realloc((p), (n), MALLOC_CAP_SPIRAM)
#define STBI_FREE(p) heap_caps_free(p)
#include "../../lib/stb/stb_image.h"
#endif

#if !LV_USE_TJPGD
#undef LV_USE_TJPGD
#define LV_USE_TJPGD 1
#endif
#include "../../lib/lvgl/src/libs/tjpgd/tjpgd.h"

namespace UI::Jpeg {
bool enabled() { return true; }

namespace {
constexpr size_t maxPixels = 256 * 1024;
size_t livePixels = 0;

struct Picture {
    lv_image_dsc_t image{};
    uint8_t* pixels = nullptr;

    ~Picture() {
        if (pixels) {
            lv_image_cache_drop(&image);
            livePixels -= image.header.w * image.header.h;
            heap_caps_free(pixels);
        }
    }

    bool allocate(unsigned w, unsigned h) {
        if (!w || !h || w > 1024 || h > 1024 || w*h > maxPixels)
            return false;
        if (livePixels + w*h > 2 * maxPixels)
            return false;
        const auto stride = (3*w + 3) & ~3u;
        pixels = static_cast<uint8_t*>(heap_caps_malloc(stride*h, MALLOC_CAP_SPIRAM));
        if (!pixels)
            return false;
        livePixels += w*h;
        image.header.magic = LV_IMAGE_HEADER_MAGIC;
        image.header.cf = LV_COLOR_FORMAT_RGB888;
        image.header.w = w;
        image.header.h = h;
        image.header.stride = stride;
        image.data_size = stride*h;
        image.data = pixels;
        return true;
    }
};

struct Decoder {
    JDEC jd{};
    alignas(8) uint8_t work[4096];
    std::string_view input;
    Picture* output = nullptr;
    unsigned step = 1;

    // Keep the HTML box independent of the smaller backing raster.
    bool prepare(unsigned w, unsigned h, int32_t& width, int32_t& height) {
        if (!w || !h || w > 4096 || h > 4096 || w*h > 4194304)
            return false;
        if (width <= 0 && height <= 0)
            width = w;
        if (height <= 0)
            height = std::clamp<int64_t>((int64_t(width)*h + w/2)/w, 1, 4096);
        if (width <= 0)
            width = std::clamp<int64_t>((int64_t(height)*w + h/2)/h, 1, 4096);
        for (; step <= 16; step *= 2) {
            const unsigned x = (w + step - 1)/step, y = (h + step - 1)/step;
            const bool tooBig = x > 1024 || y > 1024 || x*y > maxPixels;
            const bool smaller = x/2 >= unsigned(width) && y/2 >= unsigned(height);
            const bool room = livePixels + x*y <= 2 * maxPixels;
            if (!tooBig && !smaller && room)
                return output->allocate(x, y);
        }
        return false;
    }

    // TJpgDec emits BGR blocks aligned on 8-pixel boundaries. Only keep
    // samples belonging to this block, including the uneven final row.
    void sample(const uint8_t* src, unsigned x, unsigned y, unsigned w, unsigned h, bool rgb) {
        const auto stride = output->image.header.stride;
        for (unsigned j = (step - y%step)%step; j < h; j += step) {
            auto* dst = output->pixels + (y+j)/step * stride;
            for (unsigned i = (step - x%step)%step; i < w; i += step) {
                const auto* p = src + (j*w+i)*3;
                auto* q = dst + (x+i)/step*3;
                q[0] = p[rgb ? 2 : 0];
                q[1] = p[1];
                q[2] = p[rgb ? 0 : 2];
            }
        }
    }

    static size_t read(JDEC* jd, uint8_t* buffer, size_t count) {
        auto& bytes = static_cast<Decoder*>(jd->device)->input;
        count = std::min(count, bytes.size());
        if (buffer && count)
            std::memcpy(buffer, bytes.data(), count);
        bytes.remove_prefix(count);
        return count;
    }

    static int write(JDEC* jd, void* block, JRECT* area) {
        auto& decoder = *static_cast<Decoder*>(jd->device);
        const bool inside = area->left <= area->right && area->top <= area->bottom &&
                            area->right < jd->width && area->bottom < jd->height;
        if (!inside)
            return 0;
        decoder.sample(static_cast<const uint8_t*>(block), area->left, area->top,
                       area->right-area->left+1, area->bottom-area->top+1, false);
        return 1;
    }

    bool decode(std::string_view bytes, Picture& pic, int32_t& width, int32_t& height) {
        input = bytes;
        output = &pic;
        const auto result = jd_prepare(&jd, read, work, sizeof(work), this);
        if (result == JDR_OK) {
            if (!prepare(jd.width, jd.height, width, height))
                return false;
            return jd_decomp(&jd, write, 0) == JDR_OK;
        }
#if TELA_PROGRESSIVE_JPEG
        const auto* data = reinterpret_cast<const uint8_t*>(bytes.data());
        int w, h, channels;
        const bool valid = stbi_info_from_memory(data, bytes.size(), &w, &h, &channels);
        if (!valid || w <= 0 || h <= 0 || w*h > 524288)
            return false;
        if (!prepare(w, h, width, height))
            return false;
        auto* rgb = stbi_load_from_memory(data, bytes.size(), &w, &h, &channels, 3);
        if (!rgb)
            return false;
        sample(rgb, 0, 0, w, h, true);
        stbi_image_free(rgb);
        return true;
#else
        return false;
#endif
    }
};

void release(lv_event_t* event) {
    P::Ptr<Picture> picture(static_cast<Picture*>(lv_event_get_user_data(event)));
}
} // namespace

lv_obj_t* create(lv_obj_t* parent, std::string_view bytes, int32_t& width, int32_t& height) {
    const bool jpeg = bytes.size() >= 4 && bytes.substr(0, 2) == "\xff\xd8" &&
                      bytes.find("\xff\xd9", 2) != bytes.npos;
    if (!jpeg)
        return nullptr;
    auto decoder = P::create<Decoder>();
    auto picture = P::create<Picture>();
    auto w = width, h = height;
    const bool ok = decoder && picture && decoder->decode(bytes, *picture, w, h);
    if (!ok)
        return nullptr;
    width = w;
    height = h;
    auto* image = lv_image_create(parent);
    lv_image_set_src(image, &picture->image);
    lv_obj_add_event_cb(image, release, LV_EVENT_DELETE, picture.release());
    return image;
}
} // namespace UI::Jpeg
#else
bool UI::Jpeg::enabled() { return false; }
lv_obj_t* UI::Jpeg::create(lv_obj_t*, std::string_view, int32_t&, int32_t&) {
    return nullptr;
}
#endif
