#pragma once
#include <cstddef>
#include <cstdint>

namespace Deflate {
constexpr int kNoMemory = -2;
// Raw DEFLATE, no zlib wrapper. Returns bytes produced or a negative error.
// The decoder can neither grow nor take ownership of the destination.
int decode(const uint8_t* input, size_t length, uint8_t* output, size_t capacity);
}  // namespace Deflate
