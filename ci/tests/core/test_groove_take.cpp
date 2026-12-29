#include "audio/wav_writer.h"
#include "hal/audio_output.h"
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace {
void check(bool result, const char* what) {
    if (!result) {
        std::fprintf(stderr, "%s\n", what);
        std::exit(1);
    }
}
}

int main() {
    static Audio::WavWriter recorder;
    const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto path = "groove-" + std::to_string(now) + ".wav";
    check(recorder.open(std::fopen(path.c_str(), "wbx")), "create take");
    std::array<int16_t, 127> block;
    constexpr int blocks = 400;
    for (int i = 0; i < blocks; ++i) {
        block.fill(i - 200);
        recorder.submit(block.data(), block.size());
        if (i % 43 == 0)
            check(recorder.drain(), "drain");
    }
    check(recorder.finish(), "finalize");
    auto* wav = std::fopen(path.c_str(), "rb");
    check(wav != nullptr, "read recording");
    std::array<unsigned char, 44> header{};
    check(std::fread(header.data(), 1, 44, wav) == 44, "truncated header");
    const auto u32 = [&](int pos) {
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i)
            v |= uint32_t(header[pos+i]) << (8*i);
        return v;
    };
    constexpr unsigned size = blocks * 127 * 2;
    check(u32(4) == size + 36 && u32(40) == size, "RIFF length");
    check(u32(24) == Audio::Rate && u32(28) == Audio::Rate * 2, "sample rate");
    check(header[22] == 1 && header[34] == 16, "PCM format");
    for (int i = 0; i < blocks; ++i) {
        const auto n = std::fread(block.data(), 2, block.size(), wav);
        check(n == block.size(), "lost samples");
        for (auto v : block)
            check(v == i - 200, "out of order PCM");
    }
    std::fclose(wav);
    std::remove(path.c_str());
    check(recorder.open(std::fopen(path.c_str(), "wbx")), "reopen");
    for (int i = 0; i < 150; ++i)
        recorder.submit(block.data(), block.size());
    check(!recorder.finish(), "overflow accepted as complete");
    std::remove(path.c_str());
    std::puts("Groove WAV OK: 50,800 samples, wrap, shutdown and overflow");
}
