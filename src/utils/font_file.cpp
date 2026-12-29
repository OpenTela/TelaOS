#include "utils/font_file.h"

#ifndef LVGL_MOCK_ENABLED
#include "core/sys_paths.h"
#include "utils/psram_alloc.h"
#include "utils/raw_deflate.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <string_view>

namespace UI {
namespace {
// TFZ1: uncompressed size, little-endian offsets including the end, then
// independent zlib streams. LVGL seeks through the glyph table twice.
constexpr uint32_t kBlock = 4096;
constexpr uint32_t kMaxBlocks = 256;
constexpr uint32_t kInput = kBlock + 64;

uint32_t little32(const uint8_t* p) {
    return p[0] | (p[1] << 8) | (p[2] << 16) | (uint32_t(p[3]) << 24);
}

bool unpack(const uint8_t* data, uint32_t size, uint8_t* out, uint32_t expected) {
    // zlib wrapper, no preset dictionary. The shared decoder reads raw DEFLATE.
    const auto header = data[0] * 256 + data[1];
    if (data[0] != 0x78 || (data[1] & 32) || header % 31)
        return false;
    const auto written = Deflate::decode(data + 2, size - 6, out, expected);
    if (written != static_cast<int>(expected))
        return false;
    // Adler-32 fits in two 32-bit accumulators for a 4 KiB block.
    uint32_t a = 1, b = 0;
    for (uint32_t i = 0; i < expected; ++i) {
        a += out[i];
        b += a;
    }
    const auto* sum = data + size - 4;
    return (b % 65521 == uint32_t(sum[0] * 256 + sum[1])) &&
           (a % 65521 == uint32_t(sum[2] * 256 + sum[3]));
}

struct FontFile {
    lv_fs_file_t file{};
    bool opened = false;
    bool plain = false;
    uint32_t length = 0;
    uint32_t pos = 0;
    uint32_t loaded = kMaxBlocks;
    std::array<uint8_t, 4 * (kMaxBlocks + 1)> index{};
    std::array<uint8_t, kInput> packed{};
    std::array<uint8_t, kBlock> block{};

    ~FontFile() {
        if (opened)
            lv_fs_close(&file);
    }

    bool readExact(void* buf, uint32_t size) {
        uint32_t got = 0;
        return lv_fs_read(&file, buf, size, &got) == LV_FS_RES_OK && got == size;
    }

    uint32_t offset(uint32_t n) const {
        return little32(index.data() + n * 4);
    }

    bool open(const char* name) {
        const auto path = P::String(SYS_LVGL_PREFIX SYS_FONTS) + name;
        opened = lv_fs_open(&file, path.c_str(), LV_FS_MODE_RD) == LV_FS_RES_OK;
        if (!opened)
            return false;
        uint32_t fileSize = 0;
        const bool measured = lv_fs_seek(&file, 0, LV_FS_SEEK_END) == LV_FS_RES_OK &&
                              lv_fs_tell(&file, &fileSize) == LV_FS_RES_OK;
        if (!measured || lv_fs_seek(&file, 0, LV_FS_SEEK_SET))
            return false;
        uint8_t head[8];
        if (!readExact(head, sizeof(head)))
            return false;
        if (std::memcmp(head + 4, "head", 4) == 0) {
            plain = true;
            length = fileSize;
            return lv_fs_seek(&file, 0, LV_FS_SEEK_SET) == LV_FS_RES_OK;
        }
        if (std::memcmp(head, "TFZ1", 4))
            return false;
        length = little32(head + 4);
        if (!length || length > kMaxBlocks * kBlock)
            return false;
        const auto count = (length + kBlock - 1) / kBlock;
        const auto bytes = (count + 1) * 4;
        if (!readExact(index.data(), bytes))
            return false;
        if (offset(0) != 8 + bytes || offset(count) != fileSize)
            return false;
        for (uint32_t i = 0; i < count; ++i) {
            const auto start = offset(i), end = offset(i + 1);
            if (end <= start || end - start <= 6 || end - start > kInput)
                return false;
        }
        return true;
    }

    bool fetch(uint32_t n) {
        if (n == loaded)
            return true;
        const auto start = offset(n);
        const auto size = offset(n + 1) - start;
        if (lv_fs_seek(&file, start, LV_FS_SEEK_SET) != LV_FS_RES_OK)
            return false;
        if (!readExact(packed.data(), size))
            return false;
        loaded = kMaxBlocks;
        const auto need = std::min(kBlock, length - n * kBlock);
        if (!unpack(packed.data(), size, block.data(), need))
            return false;
        loaded = n;
        return true;
    }

    lv_fs_res_t read(uint8_t* out, uint32_t size, uint32_t* got) {
        *got = 0;
        // The binfont reader expects exact reads, even when it passes no count.
        if (size > length - pos)
            return LV_FS_RES_FS_ERR;
        if (plain) {
            if (!readExact(out, size))
                return LV_FS_RES_FS_ERR;
            *got = size;
            pos += size;
            return LV_FS_RES_OK;
        }
        while (*got < size) {
            if (!fetch(pos / kBlock))
                return LV_FS_RES_FS_ERR;
            const auto start = pos % kBlock;
            const auto count = std::min(size - *got, kBlock - start);
            std::memcpy(out + *got, block.data() + start, count);
            pos += count;
            *got += count;
        }
        return LV_FS_RES_OK;
    }
};

void* openFont(lv_fs_drv_t*, const char* name, lv_fs_mode_t mode) {
    const std::string_view file(name);
    const bool local = file.find_first_of("/\\:") == std::string_view::npos &&
                       file.size() > 6 && file.substr(file.size() - 6) == "px.bin";
    if (!local || mode != LV_FS_MODE_RD)
        return nullptr;
    auto fp = P::create<FontFile>();
    if (!fp || !fp->open(name))
        return nullptr;
    return fp.release();
}

lv_fs_res_t closeFont(lv_fs_drv_t*, void* handle) {
    P::Ptr<FontFile> fp(static_cast<FontFile*>(handle));
    return LV_FS_RES_OK;
}

lv_fs_res_t readFont(lv_fs_drv_t*, void* handle, void* out, uint32_t size, uint32_t* got) {
    return static_cast<FontFile*>(handle)->read(static_cast<uint8_t*>(out), size, got);
}

lv_fs_res_t seekFont(lv_fs_drv_t*, void* handle, uint32_t offset, lv_fs_whence_t whence) {
    auto& fp = *static_cast<FontFile*>(handle);
    const uint32_t base = whence == LV_FS_SEEK_CUR ? fp.pos : whence == LV_FS_SEEK_END ? fp.length : 0;
    if (offset > fp.length - base)
        return LV_FS_RES_INV_PARAM;
    const auto next = base + offset;
    const bool failed = fp.plain && lv_fs_seek(&fp.file, next, LV_FS_SEEK_SET) != LV_FS_RES_OK;
    if (failed)
        return LV_FS_RES_FS_ERR;
    fp.pos = next;
    return LV_FS_RES_OK;
}

lv_fs_res_t tellFont(lv_fs_drv_t*, void* handle, uint32_t* pos) {
    *pos = static_cast<FontFile*>(handle)->pos;
    return LV_FS_RES_OK;
}
}  // namespace

lv_font_t* loadBinaryFont(const char* name) {
    // Private read-only adapter for LVGL. Its buffers live only until the
    // loader closes the file. Painting uses the ordinary resident font.
    static lv_fs_drv_t driver;
    const auto* existing = lv_fs_get_drv('F');
    if (!existing) {
        lv_fs_drv_init(&driver);
        driver.letter = 'F';
        driver.open_cb = openFont;
        driver.close_cb = closeFont;
        driver.read_cb = readFont;
        driver.seek_cb = seekFont;
        driver.tell_cb = tellFont;
        lv_fs_drv_register(&driver);
    } else if (existing != &driver) {
        return nullptr;
    }
    return lv_binfont_create((P::String("F:") + name).c_str());
}
}  // namespace UI
#endif
