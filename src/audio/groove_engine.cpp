#include "audio/groove_engine.h"
#include <algorithm>
#include <cmath>

namespace Groove {
namespace {
constexpr float FullScale = 24000.0f;

inline float limit(float x) {
    return x / (1.0f + std::abs(x));
}

inline float wrap(float x) {
    return x >= 1.0f ? x - 1.0f : x;
}

bool between(int value, int lo, int hi) {
    return value >= lo && value <= hi;
}
}

bool Program::setPattern(std::string_view digits) {
    if (digits.size() != notes.size())
        return false;
    for (char c : digits) {
        if (c < '0' || c > '8')
            return false;
    }
    for (size_t i = 0; i < digits.size(); ++i)
        notes[i] = digits[i] - '0';
    return true;
}

bool Program::valid() const {
    const bool clock = between(bpm, 80, 190) && between(swing, 0, 3);
    const bool tone = between(drive, 0, 3) && between(shape, 0, 3);
    const bool hit = between(trigger, 0, Tracks) && between(key, 1, 8);
    const bool filter = between(cutoff, 0, 7) && between(resonance, 0, 7);
    const bool masks = between(accents, 0, 65535) && between(slides, 0, 65535);
    return clock && tone && hit && filter && masks && between(effect, 0, 7);
}

void Engine::reset() {
    program_ = Program{};
    step_ = 0;
    ticks_ = 0;
    random_ = 480;
    voices_.fill(Voice{});
    targetPitch_ = accent_ = cutoff_ = resonance_ = 0;
    stepAge_ = panelHz_ = 0;
    panelHistory_.fill(0);
    for (unsigned i = 0; i < sine_.size(); ++i)
        sine_[i] = std::sin(i * (6.28318530718f / sine_.size()));
    echo_.fill(0);
    history_.fill(0);
    cursor_ = echoIndex_ = age_ = beat_ = 0;
    active_ = 0;
    duck_ = grit_ = crushed_ = previous_ = filtered_ = wet_ = gate_ = 0;
}

void Engine::apply(const Program& program) {
    if (!program.valid())
        return;
    if (!program.play || !program_.play) {
        ticks_ = 0;
        step_ = 0;
    }
    if (program.acid != program_.acid) {
        voices_[5] = Voice{};
        cutoff_ = program.cutoff / 7.f;
        resonance_ = program.resonance / 7.f;
        accent_ = 0;
    }
    const bool starting = program.panel && program.play && !(program_.panel && program_.play);
    if (starting) {
        panelHz_ = 500;
        panelHistory_.fill(0);
    }
    program_ = program;
    if (program.trigger)
        strike(program.trigger - 1, program.key);
}

void Engine::strike(unsigned track, unsigned key, bool accented, bool slide) {
    static constexpr std::array<float, 8> pitch{
        65.4064f, 77.7817f, 87.3071f, 97.9989f, 116.541f, 130.813f, 155.563f, 195.998f
    };
    if (key == 0 || key > pitch.size())
        return;
    auto& v = voices_[track];
    if (program_.acid && track == 5) {
        targetPitch_ = pitch[key - 1] * 2.f / Rate;
        accent_ = accented ? 1.f : 0.f;
        const bool legato = slide && v.envelope > .08f;
        // A slide keeps the oscillator, filter and envelope moving across the step.
        if (legato) {
            v.age = 0;
            v.envelope = 1.f;
            if (accented)
                v.transient = 1.f;
            return;
        }
        v = Voice{};
        v.increment = targetPitch_;
        v.envelope = 1.f;
        v.transient = 1.f;
        return;
    }
    v = Voice{};
    v.envelope = 1;
    v.transient = 1;
    const auto octave = track == 5 ? 4.0f : 1.0f;
    v.increment = pitch[key - 1] * octave / Rate;
    if (track == 0)
        duck_ = 1;
}

void Engine::advance() {
    if (!program_.play)
        return;
    if (ticks_ <= 0) {
        const unsigned column = step_ % Steps;
        step_ = column + 1;
        stepAge_ = 0;
        const unsigned bit = 1u << column;
        for (unsigned row = 0; row < Tracks; ++row) {
            const auto key = program_.notes[row * Steps + column];
            if (key)
                strike(row, key, program_.accents & bit, program_.slides & bit);
        }
        // Carry the fractional timing error to the next step. Swing changes
        // alternate step lengths in opposite directions, preserving the bar.
        const int offset = program_.swing * 8;
        const int length = column % 2 == 0 ? 100 + offset : 100 - offset;
        ticks_ += Rate * 15 * length;
    }
    ++stepAge_;
    ticks_ -= program_.bpm * 100;
}

float Engine::noise() {
    random_ ^= random_ << 13;
    random_ ^= random_ >> 17;
    random_ ^= random_ << 5;
    return (random_ >> 8) * (1.0f / 8388608.0f) - 1;
}

float Engine::sine(float phase) const {
    const unsigned i = static_cast<unsigned>((phase + 2.0f) * sine_.size());
    return sine_[i & (sine_.size() - 1)];
}

float Engine::wave(float phase, float base) const {
    switch (program_.shape) {
    case 1: return sine(phase + .374f * sine(3 * phase));
    case 2: return sine(.621f * sine(phase));
    case 3: return sine(phase) * (.33f + .67f * sine(phase * 7 + .25f));
    default: return base;
    }
}

float Engine::renderAcid(Voice& v) {
    // At 24 kHz a glide reaches 95% of its target in about 52 ms.
    v.increment += .0024f * (targetPitch_ - v.increment);
    v.phase = wrap(v.phase + v.increment);
    v.attack += .034f * (1.f - v.attack);
    v.envelope *= .99952f;
    cutoff_ += .005f * (program_.cutoff * (1.f / 7) - cutoff_);
    resonance_ += .005f * (program_.resonance * (1.f / 7) - resonance_);

    // The filter opens sharply on accented steps. Its decay runs independently
    // of the amplitude envelope, so legato notes can slide under a closing filter.
    const float sweep = .17f + .29f * cutoff_ + .22f * accent_;
    const float frequency = .025f + .31f * cutoff_ * cutoff_ + sweep * v.transient;
    const float damping = .085f + .94f * (1.f - resonance_);
    const float saw = wave(v.phase, 2.f * v.phase - 1.f);
    v.low += frequency * v.band;
    v.band += frequency * (saw - v.low - damping * v.band);
    const float bite = v.low + (.13f + .47f * resonance_) * v.band;
    const float pressure = 1.65f + 2.4f * grit_ + 1.1f * accent_;
    const float gain = (.65f + .22f * accent_) * v.attack * v.envelope;
    v.transient *= .99922f - .00022f * accent_;
    return gain * limit(pressure * bite);
}

float Engine::renderVoice(unsigned track) {
    auto& v = voices_[track];
    if (v.envelope < .006f)
        return 0;
    ++v.age;
    const float gain = v.envelope;
    switch (track) {
    case 0: { // Kick, fast pitch drop followed by a low tail.
        v.phase = wrap(v.phase + (47 + 230 * v.transient) / Rate);
        v.transient *= .9971f;
        v.envelope *= .99960f;
        if (program_.acid) {
            const float edge = (.19f + .36f * v.transient) * sine(3.f * v.phase);
            return 1.12f * limit(4.f * gain * (sine(v.phase) + edge));
        }
        return .93f * limit(3.1f * gain * sine(v.phase));
    }
    case 1: { // Snare
        v.phase = wrap(v.phase + (178 + 100 * v.transient) / Rate);
        v.transient *= .9984f;
        v.envelope *= .99929f;
        return (.58f * noise() + .52f * sine(v.phase) * gain) * gain;
    }
    case 2: { // High-passed hat
        const float n = noise();
        const float high = n - v.low;
        v.low = n;
        v.envelope *= .998f;
        if (program_.acid)
            return .39f * limit(high * 2.1f) * gain;
        return .22f * high * gain;
    }
    case 3: { // Clap, three noise bursts then a decay
        v.low += .56f * (noise() - v.low);
        const bool burst = v.age <= 792 && v.age % 264 == 0;
        v.envelope = burst ? 1.f : gain * (v.age <= 792 ? .993f : .9991f);
        return .84f * v.low * gain;
    }
    default:
        break;
    }
    if (program_.acid && track == 5)
        return renderAcid(v);
    v.attack += .034f * (1 - v.attack);
    v.phase = wrap(v.phase + v.increment);
    v.envelope *= .99960f;
    if (track == 4) {
        if (program_.acid) {
            const float teeth = .32f * (2.f * v.phase - 1.f) + .17f * sine(2.f * v.phase);
            const float bass = limit((sine(v.phase) + teeth) * (2.8f + 5.f * grit_));
            return bass * gain * v.attack * (1.f - .84f * duck_);
        }
        const float base = sine(v.phase) + .4f * sine(v.phase * 2) + .2f * sine(v.phase * 3);
        const float bass = limit(wave(v.phase, base) * (2 + 6 * grit_));
        return .9f * bass * gain * v.attack * (1 - .73f * duck_);
    }
    const float saw = wave(v.phase, 2 * v.phase - 1);
    const float cutoff = .13f + (.61f + .18f * grit_) * v.transient;
    v.transient *= .99931f;
    v.low += cutoff * v.band;
    v.band += cutoff * (saw - v.low - .34f * v.band);
    return .57f * limit(2 * v.low) * gain * v.attack;
}

float Engine::delay(unsigned samples) const {
    const unsigned index = (cursor_ - samples) & (history_.size() - 1);
    return history_[index] / FullScale;
}

// The panel has just one pitch at a time. Give attacks short slots, then
// interleave bass and lead while their real envelopes overlap. The DMA block
// sets the 5.33 ms slot length, independently of display refresh.
unsigned Engine::panelPitch() const {
    const auto& kick = voices_[0];
    const auto& snare = voices_[1];
    const auto& hat = voices_[2];
    const auto& clap = voices_[3];
    const auto& bass = voices_[4];
    const auto& lead = voices_[5];
    const unsigned slot = (stepAge_ - 1) / 128;
    if (kick.envelope > .65f && kick.age <= 640)
        return 500 + static_cast<unsigned>(1880.f * kick.transient);
    if (hat.envelope > .2f && hat.age <= 768)
        return 2390 + random_ % 739;
    if (clap.envelope > .22f && clap.age < 1120)
        return 1230 + random_ % 1470;
    if (snare.envelope > .18f && snare.age < 1220)
        return slot % 2 ? 906 : 1870 + random_ % 860;

    const bool bassOn = bass.envelope > .13f;
    const bool leadOn = lead.envelope > .11f;
    const bool bassSlot = slot % 7 >= 4;
    if (bassOn && (!leadOn || bassSlot))
        return static_cast<unsigned>(bass.increment * Rate * 8.f + .5f);
    if (!leadOn)
        return 500;

    const unsigned pitch = static_cast<unsigned>(lead.increment * Rate * 4.f + .5f);
    const float sweep = lead.transient * (.1f + .46f * cutoff_ + .27f * accent_);
    const bool overtone = slot % 5 < static_cast<unsigned>(3.f * resonance_);
    if (overtone)
        return pitch * 2;
    const float rasp = slot % 2 ? .047f * grit_ : 0.f;
    return static_cast<unsigned>(pitch * (1.f + sweep + rasp));
}

void Engine::updatePanel() {
    const unsigned index = (cursor_ - 1) / 128;
    const auto live = std::clamp(panelPitch(), 500u, 3136u);
    panelHistory_[index % panelHistory_.size()] = static_cast<uint16_t>(live);
    panelHz_ = live;
    if (!active_)
        return;

    // Read the same slice of the performance as the PCM effects, at block rate.
    const unsigned t = age_ % beat_;
    unsigned lag = 0;
    if (active_ <= 4) {
        const unsigned length = beat_ >> active_;
        lag = length + t - t % length;
    } else if (active_ == 5) {
        lag = 2 * (age_ % (beat_ / 2)) + 1;
    } else if (active_ == 6) {
        lag = static_cast<unsigned>(.47f * t * t / beat_);
    } else {
        if (gate_ < .5f)
            panelHz_ = 500;
        return;
    }
    const unsigned sample = index - (lag + 64) / 128;
    const unsigned prior = panelHistory_[sample % panelHistory_.size()];
    if (prior)
        panelHz_ = prior;
}

unsigned Engine::panelHz() const {
    const bool enabled = program_.play && program_.panel;
    return enabled ? panelHz_ : 0;
}

float Engine::processEffect(float input) {
    const int requested = program_.play ? program_.effect : 0;
    if (!requested && !active_) {
        history_[cursor_++ & (history_.size() - 1)] = static_cast<int16_t>(input * FullScale);
        return input;
    }
    history_[cursor_ & (history_.size() - 1)] = static_cast<int16_t>(input * FullScale);
    const unsigned period = 60 * Rate / program_.bpm;
    const bool change = requested != active_ || period != beat_;
    if (change && wet_ == 0) {
        beat_ = period;
        active_ = requested;
        age_ = 0;
    }
    float processed = input;
    if (active_) {
        const float fade = 1.0f / 72;
        wet_ = std::clamp(wet_ + (change ? -fade : fade), 0.0f, 1.0f);
        const unsigned t = age_ % beat_;
        if (active_ <= 4) {
            const unsigned length = beat_ >> active_;
            const unsigned pos = t % length;
            const unsigned offset = length + t - pos;
            processed = delay(offset);
            if (pos + 40 > length) {
                const float mix = (pos + 40 - length) / 40.f;
                processed += mix * (delay(offset + length) - processed);
            }
        } else if (active_ == 5) {
            const unsigned half = beat_ / 2;
            const unsigned pos = age_ % half;
            const unsigned edge = std::min(pos, half - pos - 1);
            processed = delay(2 * pos + 1) * std::min(1.0f, edge / 56.f);
        } else if (active_ == 6) {
            const float lag = .47f * t * t / beat_;
            const unsigned offset = static_cast<unsigned>(lag);
            const float slowed = delay(offset) + (lag - offset) * (delay(offset + 1) - delay(offset));
            processed = slowed * std::min(1.f, (beat_ - t) / 200.f);
        } else {
            const unsigned gatePeriod = beat_ / 8;
            const bool open = age_ % gatePeriod < gatePeriod / 2;
            const float target = open ? 1.f : .015f;
            gate_ += .09f * (target - gate_);
            processed = input * gate_;
        }
        ++age_;
    }
    ++cursor_;
    return input + .89f * wet_ * (processed - input);
}

int16_t Engine::next() {
    advance();
    duck_ *= .99904f;
    grit_ += .003f * (program_.drive / 3.f - grit_);
    float mix = 0;
    for (unsigned i = 0; i < Tracks - 1; ++i)
        mix += renderVoice(i);
    const float lead = renderVoice(5);
    const float echo = echo_[echoIndex_] / FullScale;
    echo_[echoIndex_] = static_cast<int16_t>((lead + .3f * echo) * FullScale);
    echoIndex_ = (echoIndex_ + 1) % echo_.size();
    mix += lead + .32f * echo;
    const float clean = limit(mix);
    const float dirty = limit(mix * (1.2f + grit_ * 7));
    if ((cursor_ & 3) == 0)
        crushed_ = static_cast<int>(dirty * 23) / 23.f;
    const float crush = std::max(0.f, 3 * grit_ - 2) * .63f;
    const float driven = dirty + crush * (crushed_ - dirty);
    const float result = processEffect(clean + grit_ * (driven - clean));
    if (program_.panel && program_.play && cursor_ % 128 == 0)
        updatePanel();
    filtered_ = result - previous_ + .994f * filtered_;
    previous_ = result;
    return static_cast<int16_t>(FullScale * limit(1.6f * filtered_));
}
} // namespace Groove
