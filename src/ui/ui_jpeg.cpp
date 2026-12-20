#include "ui/ui_jpeg.h"

#ifndef TELA_SUPPORT_JPEG
#define TELA_SUPPORT_JPEG 1
#endif

#if TELA_SUPPORT_JPEG && !defined(LVGL_MOCK_ENABLED)
#include "utils/psram_alloc.h"
#include <algorithm>
#include <cstring>

#if !LV_USE_TJPGD
#undef LV_USE_TJPGD
#define LV_USE_TJPGD 1
#endif
#include "../../lib/lvgl/src/libs/tjpgd/tjpgd.h"

namespace UI::Jpeg {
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

    static size_t read(JDEC* jd, uint8_t* buffer, size_t count) {
        auto& bytes = static_cast<Decoder*>(jd->device)->input;
        count = std::min(count, bytes.size());
        if (buffer && count)
            std::memcpy(buffer, bytes.data(), count);
        bytes.remove_prefix(count);
        return count;
    }

    static int write(JDEC* jd, void* block, JRECT* area) {
        auto& pic = *static_cast<Decoder*>(jd->device)->output;
        const auto stride = pic.image.header.stride;
        const bool inside = area->left <= area->right && area->top <= area->bottom &&
                            area->right < jd->width && area->bottom < jd->height;
        if (!inside)
            return 0;
        const size_t width = (area->right - area->left + 1) * 3;
        const auto* src = static_cast<const uint8_t*>(block);
        for (unsigned y = area->top; y <= area->bottom; ++y) {
            std::memcpy(pic.pixels + y*stride + area->left*3, src, width);
            src += width;
        }
        return 1;
    }

    bool decode(std::string_view bytes, Picture& pic) {
        input = bytes;
        output = &pic;
        const auto result = jd_prepare(&jd, read, work, sizeof(work), this);
        if (result != JDR_OK || !pic.allocate(jd.width, jd.height))
            return false;
        return jd_decomp(&jd, write, 0) == JDR_OK;
    }
};

void release(lv_event_t* event) {
    P::Ptr<Picture> picture(static_cast<Picture*>(lv_event_get_user_data(event)));
}
} // namespace

lv_obj_t* create(lv_obj_t* parent, std::string_view bytes) {
    const bool jpeg = bytes.size() >= 4 && bytes.substr(0, 2) == "\xff\xd8" &&
                      bytes.find("\xff\xd9", 2) != bytes.npos;
    if (!jpeg)
        return nullptr;
    auto decoder = P::create<Decoder>();
    auto picture = P::create<Picture>();
    if (!decoder || !picture || !decoder->decode(bytes, *picture))
        return nullptr;
    auto* image = lv_image_create(parent);
    lv_image_set_src(image, &picture->image);
    lv_obj_add_event_cb(image, release, LV_EVENT_DELETE, picture.release());
    return image;
}
} // namespace UI::Jpeg
#else
lv_obj_t* UI::Jpeg::create(lv_obj_t*, std::string_view) {
    return nullptr;
}
#endif
