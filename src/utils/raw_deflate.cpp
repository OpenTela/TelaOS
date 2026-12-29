#include "utils/raw_deflate.h"

#ifndef LVGL_MOCK_ENABLED
#include "utils/psram_alloc.h"
#include <climits>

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

namespace Deflate {
int decode(const uint8_t* input, size_t length, uint8_t* output, size_t capacity) {
    if (!input || !output || !length || capacity > INT_MAX)
        return -1;
    // The public stb wrapper keeps both Huffman tables on the caller's stack.
    auto reader = P::create<stbi__zbuf>();
    if (!reader)
        return kNoMemory;
    reader->zbuffer = const_cast<uint8_t*>(input);
    reader->zbuffer_end = reader->zbuffer + length;
    auto* out = reinterpret_cast<char*>(output);
    const bool ok = stbi__do_zlib(reader.get(), out, static_cast<int>(capacity), 0, 0);
    return ok ? static_cast<int>(reader->zout - reader->zout_start) : -1;
}
}  // namespace Deflate
#endif
