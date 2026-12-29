#pragma once

#include "audio/groove_control.h"
#include "utils/psram_alloc.h"
#include <atomic>
#include <mutex>

namespace Groove {
// One instrument per app. Control messages cross from the UI to the PCM callback.
class Instrument final : public Control, private Audio::Source {
public:
    explicit Instrument(Audio::Output& device) : device_(device), tone_(device.tone()) {}
    bool apply(const Program& program) override;
    int position() const override;
    bool record(bool begin) override;
    bool recording() const override { return device_.recording(); }
    bool speaker() const override { return device_.speaker(); }
    bool supportsTone() const override { return tone_ != nullptr; }
    unsigned tone(unsigned hz) override;
    unsigned panelHz() const override { return tone_ ? tone_->frequency() : 0; }
    unsigned energy() const override { return peak_.load(); }
    std::string_view filename() const override { return device_.filename(); }
    void close() override;

private:
    bool start();
    void render(int16_t* samples, unsigned frames) override;
    void receive();

    Audio::Output& device_;
    Audio::Tone* tone_;
    P::Ptr<Engine> engine_;
    std::atomic<int> position_{0};
    std::atomic<unsigned> peak_{0};
    bool sequence_ = false;
    bool renderTone_ = false;

    std::mutex lock_;
    Program latest_;
    struct Hit { int track; int key; };
    std::array<Hit, 8> hits_{};
    unsigned pendingHits_ = 0;
    bool pending_ = false;
    bool stop_ = false;
};
} // namespace Groove
