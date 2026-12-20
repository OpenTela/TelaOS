#pragma once
#include "core/http.h"

namespace BLEBridge {
// R+ / R! | request id (u32 LE) | offset (u32 LE) | payload.
// Payload starts with status and final URL length (u16 LE each).
struct Reply {
    enum class Result { More, Done, Invalid };
    P::String data, url;
    int status = 0;

    static uint32_t number(const char* ptr, unsigned bytes) {
        uint32_t value = 0;
        for (unsigned i = 0; i < bytes; ++i)
            value |= uint32_t(uint8_t(ptr[i])) << (8 * i);
        return value;
    }

    Result append(std::string_view packet) {
        const auto kind = packet.substr(0, 2);
        if (packet.size() <= 10 || (kind != "R+" && kind != "R!"))
            return Result::Invalid;
        const auto offset = number(packet.data() + 6, 4);
        const size_t total = data.size() + packet.size() - 10;
        const bool overflow = total > Http::Request::limit + 1028;
        if (offset != data.size() || overflow)
            return Result::Invalid;
        data.append(packet.data() + 10, packet.size() - 10);
        if (kind == "R+")
            return Result::More;
        if (data.size() < 4)
            return Result::Invalid;
        const size_t length = number(data.data() + 2, 2);
        if (length > 1024 || length + 4 > data.size())
            return Result::Invalid;
        status = number(data.data(), 2);
        url.assign(data.data() + 4, length);
        data.erase(0, 4 + length);
        return Result::Done;
    }
};
}  // namespace BLEBridge
