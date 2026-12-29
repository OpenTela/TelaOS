#include "audio/groove_instrument.h"
#include "audio/pcm_recorder.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>

namespace {
void require(bool ok, const char* message) {
    if (!ok) {
        std::fprintf(stderr, "%s\n", message);
        std::exit(1);
    }
}

using Block = std::array<int16_t, Audio::BlockFrames>;

// This device has no dependency on a tempo, grid or instrument.
class Device final : public Audio::Output {
public:
    bool open(Audio::Source& source) override {
        if (source_)
            return false;
        source_ = &source;
        return true;
    }
    void close() override { source_ = nullptr; }
    bool healthy() const override { return true; }
    bool speaker() const override { return true; }
    bool recording() const override { return false; }
    bool record(bool) override { return false; }
    std::string_view filename() const override { return {}; }

    void pull(Block& block) {
        require(source_ != nullptr, "missing source");
        source_->render(block.data(), block.size());
    }

private:
    Audio::Source* source_ = nullptr;
};

struct Calibration final : Audio::Source {
    void render(int16_t* samples, unsigned frames) override {
        std::fill_n(samples, frames, 42);
    }
};

void stopUnderLoad() {
    Device output;
    Groove::Instrument instrument(output);
    Groove::Program command;
    command.play = true;
    command.notes[0] = 1;
    require(instrument.apply(command), "start");
    Block block;
    output.pull(block);
    require(instrument.position() == 1, "first step");
    command.trigger = 1;
    for (unsigned i = 0; i < 8; ++i)
        require(instrument.apply(command), "accepted hits");
    require(!instrument.apply(command), "bounded hit queue");
    command.trigger = 0;
    for (int i = 0; i < 200; ++i) {
        command.cutoff = i % 8;
        require(instrument.apply(command), "filter edits need no queue slots");
    }
    command.play = false;
    require(instrument.apply(command), "stop blocked by UI traffic");
    for (int i = 0; i < 32; ++i)
        output.pull(block);
    require(instrument.position() == 0, "queued command restarted transport");

    command.play = true;
    require(instrument.apply(command), "restart");
    for (int i = 0; i < 32; ++i)
        output.pull(block);
    require(instrument.position() > 1, "transport stalled");
    command.play = false;
    require(instrument.apply(command), "fast stop");
    command.play = true;
    require(instrument.apply(command), "fast restart");
    output.pull(block);
    require(instrument.position() == 1, "stop edge lost before next callback");
    instrument.close();
    Calibration signal;
    require(output.open(signal), "device not released");
    output.pull(block);
    require(block.front() == 42 && block.back() == 42, "plain PCM source");
    output.close();
}

void recordingWithoutStatus() {
    Audio::Recorder recorder;
    auto* file = std::tmpfile();
    require(recorder.begin([file]{ return file; }), "begin recording");
    Block block{};
    for (int i = 0; i < 375; ++i) {
        block.fill(i);
        recorder.submit(block.data(), block.size());
        if (i % 5 == 0)
            require(recorder.service(), "background writer");
    }
    require(recorder.service(), "drain");
    const auto end = std::ftell(file);
    require(end == 96044, "two seconds of PCM");
    require(std::fseek(file, 40, SEEK_SET) == 0, "seek to data size");
    uint32_t committed = 0;
    const auto count = std::fread(&committed, sizeof(committed), 1, file);
    require(count == 1 && committed >= 48000, "no playable prefix");
    std::fseek(file, end, SEEK_SET);
    recorder.stop();
    recorder.submit(block.data(), block.size());
    require(!recorder.service(), "stop worker");
    require(recorder.release(), "save");
    require(!recorder.active(), "stale recording state");
    require(recorder.begin([] { return std::tmpfile(); }), "restart recording");
    for (int i = 0; i < 150; ++i)
        recorder.submit(block.data(), block.size());
    require(!recorder.service(), "stalled writer not detected");
    require(!recorder.active(), "error still recording");
    require(!recorder.release(), "incomplete WAV reported as saved");
}
}

int main() {
    stopUnderLoad();
    recordingWithoutStatus();
    std::puts("PCM source, transport saturation, recording and WAV checkpoints OK");
}
