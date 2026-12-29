#include "audio/wav_writer.h"
#include "hal/audio_output.h"
#include <algorithm>
#include <limits>

namespace Audio {
WavWriter::~WavWriter() {
    if (active())
        finish();
}

bool WavWriter::open(std::FILE* output) {
    if (!output || active())
        return false;
    bytes_ = 0;
    checkpoint_ = 0;
    failed_ = false;
    written_.store(0);
    read_.store(0);
    overflow_.store(false);
    file_ = output;
    if (writeHeader())
        return true;
    std::fclose(file_);
    file_ = nullptr;
    return false;
}

bool WavWriter::writeHeader() {
    std::array<uint8_t, 44> header{};
    const auto put = [&](unsigned i, uint32_t value) {
        for (unsigned j = 0; j < 4; ++j)
            header[i + j] = uint8_t(value >> (j * 8));
    };
    const auto tag = [&](unsigned i, std::string_view word) {
        std::copy(word.begin(), word.end(), header.begin() + i);
    };
    tag(0, "RIFF");
    put(4, bytes_ + 36);
    tag(8, "WAVEfmt ");
    put(16, 16);
    header[20] = 1; // PCM
    header[22] = 1; // mono
    put(24, Rate);
    put(28, Rate * 2);
    header[32] = 2;
    header[34] = 16;
    tag(36, "data");
    put(40, bytes_);
    return std::fwrite(header.data(), 1, header.size(), file_) == header.size();
}

void WavWriter::submit(const int16_t* samples, unsigned count) {
    if (overflow_.load(std::memory_order_relaxed))
        return;
    const unsigned start = written_.load(std::memory_order_relaxed);
    const unsigned queued = start - read_.load(std::memory_order_acquire);
    if (count > Capacity - queued) {
        overflow_.store(true, std::memory_order_release);
        return;
    }
    const unsigned index = start % Capacity;
    const unsigned first = std::min(count, Capacity - index);
    std::copy_n(samples, first, pending_.data() + index);
    std::copy_n(samples + first, count - first, pending_.data());
    written_.store(start + count, std::memory_order_release);
}

bool WavWriter::drain() {
    if (!active() || failed_)
        return false;
    const unsigned end = written_.load(std::memory_order_acquire);
    unsigned start = read_.load(std::memory_order_relaxed);
    while (start != end) {
        const unsigned index = start % Capacity;
        const unsigned count = std::min(end - start, Capacity - index);
        const auto limit = std::numeric_limits<int32_t>::max() - 44u;
        if (bytes_ + count * 2 > limit) {
            failed_ = true;
            return false;
        }
        // ESP32 and the native test targets use little-endian PCM.
        const auto saved = std::fwrite(pending_.data() + index, 2, count, file_);
        bytes_ += saved * 2;
        if (saved != count) {
            failed_ = true;
            return false;
        }
        start += count;
        read_.store(start, std::memory_order_release);
    }
    // Keep a playable prefix even if the application never gets to finalize.
    // Seeking back to the append position also flushes the updated header.
    if (bytes_ - checkpoint_ >= Rate * sizeof(int16_t)) {
        const bool rewind = std::fseek(file_, 0, SEEK_SET) == 0;
        const bool header = rewind && writeHeader();
        if (!header || std::fseek(file_, bytes_ + 44, SEEK_SET)) {
            failed_ = true;
            return false;
        }
        checkpoint_ = bytes_;
    }
    return !overflow_.load(std::memory_order_acquire);
}

bool WavWriter::finish() {
    if (!active())
        return false;
    const bool complete = drain();
    const bool rewind = std::fseek(file_, 0, SEEK_SET) == 0;
    const bool header = rewind && writeHeader();
    const bool closed = std::fclose(file_) == 0;
    file_ = nullptr;
    return complete && header && closed;
}
} // namespace Audio
