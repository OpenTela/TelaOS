#pragma once

#include "hal/audio_output.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

// The render thread owns Engine. Program is a complete, copyable control message.
namespace Groove {
using Audio::Rate;
constexpr unsigned Steps = 16;
constexpr unsigned Tracks = 6;

struct Program {
    bool play = false;
    int bpm = 140;
    int swing = 0;
    int drive = 0;
    int effect = 0;
    int shape = 0;
    int trigger = 0;
    int key = 1;
    std::array<uint8_t, Steps * Tracks> notes{};
    bool acid = false;
    bool panel = false;
    int cutoff = 3;
    int resonance = 5;
    int accents = 0;
    int slides = 0;

    bool setPattern(std::string_view digits);
    bool valid() const;
};

class Engine {
public:
    void reset();
    void apply(const Program& program);
    int16_t next();
    unsigned step() const { return program_.play ? step_ : 0; }
    unsigned panelHz() const;

private:
    struct Voice {
        float phase = 0;
        float increment = 0;
        float envelope = 0;
        float attack = 0;
        float transient = 0;
        float low = 0;
        float band = 0;
        unsigned age = 0;
    };
    void strike(unsigned track, unsigned key, bool accented = false, bool slide = false);
    void advance();
    float noise();
    float sine(float phase) const;
    float wave(float phase, float base) const;
    float renderVoice(unsigned track);
    float renderAcid(Voice& voice);
    unsigned panelPitch() const;
    void updatePanel();
    float processEffect(float input);
    float delay(unsigned samples) const;

    Program program_;
    unsigned step_ = 0;
    int ticks_ = 0;
    uint32_t random_ = 480;
    std::array<Voice, Tracks> voices_{};
    float targetPitch_ = 0;
    float accent_ = 0;
    float cutoff_ = 0;
    float resonance_ = 0;
    unsigned stepAge_ = 0;
    // One pitch per 128-sample DMA block. Holds the same history span as PCM.
    std::array<uint16_t, 256> panelHistory_{};
    unsigned panelHz_ = 0;
    std::array<float, 512> sine_{};
    float duck_ = 0;
    float grit_ = 0;
    float crushed_ = 0;
    float previous_ = 0;
    float filtered_ = 0;
    unsigned echoIndex_ = 0;
    std::array<int16_t, Rate / 3> echo_{};

    // Two half-beats at 80 BPM fit even with the short crossfade.
    std::array<int16_t, 32768> history_{};
    unsigned cursor_ = 0;
    unsigned age_ = 0;
    unsigned beat_ = 0;
    int active_ = 0;
    float wet_ = 0;
    float gate_ = 0;
};
} // namespace Groove
