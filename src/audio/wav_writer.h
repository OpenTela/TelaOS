#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>

namespace Audio {
// Single producer (audio), single consumer (storage worker). No filesystem access on the audio task.
class WavWriter {
public:
    bool open(std::FILE* output);
    void submit(const int16_t* samples, unsigned count);
    bool drain();
    bool finish();
    bool active() const { return file_ != nullptr; }
    ~WavWriter();

private:
    bool writeHeader();
    static constexpr unsigned Capacity = 16384;
    std::array<int16_t, Capacity> pending_{};
    std::atomic<unsigned> written_{0};
    std::atomic<unsigned> read_{0};
    std::atomic<bool> overflow_{false};
    std::FILE* file_ = nullptr;
    uint32_t bytes_ = 0;
    uint32_t checkpoint_ = 0;
    bool failed_ = false;
};
} // namespace Audio
