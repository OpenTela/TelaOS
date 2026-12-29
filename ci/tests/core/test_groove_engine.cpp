#include "audio/groove_engine.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

using namespace Groove;

static void check(bool result, const char* message) {
    if (!result) {
        std::fprintf(stderr, "FAILED: %s\n", message);
        std::exit(1);
    }
}

static Engine synth;

static void checkClock(unsigned bpm, unsigned swing) {
    Program p;
    p.play = true;
    p.bpm = bpm;
    p.swing = swing;
    synth.reset();
    synth.apply(p);
    for (unsigned index = 0; index < 64; ++index) {
        const unsigned delay = index % 2 == 0 ? swing * 8 : 0;
        const double beats = index + 1 + delay / 100.0;
        const auto boundary = static_cast<unsigned>(std::ceil(beats * Rate * 15 / bpm - 1e-6));
        const auto begin = index * Rate * 15 / bpm;
        const auto priorDelay = index % 2 == 1 ? swing * 8 : 0;
        const double previous = index + priorDelay / 100.0;
        const auto start = static_cast<unsigned>(std::ceil(previous * Rate * 15 / bpm - 1e-6));
        check(start >= begin, "early step");
        for (auto i = start; i < boundary; ++i) {
            synth.next();
            check(synth.step() == index % 16 + 1, "tempo or swing drift");
        }
    }
}

static unsigned fingerprint(Program p) {
    synth.reset();
    synth.apply(p);
    unsigned digest = 17;
    int peak = 0;
    for (unsigned i = 0; i < Rate; ++i) {
        int sample = synth.next();
        peak = std::max(peak, std::abs(sample));
        digest = digest * 33 + unsigned(sample);
    }
    check(peak > 100 && peak <= 24000, "silent or clipped");
    return digest;
}

static unsigned panelBlock() {
    for (unsigned i = 0; i < 128; ++i)
        synth.next();
    const unsigned hz = synth.panelHz();
    check(hz >= 500 && hz <= 3136, "panel pitch outside range");
    return hz;
}

static void checkPanel() {
    Program p;
    p.play = p.acid = p.panel = true;
    p.bpm = 150; // exactly 2400 samples per step
    p.resonance = 0;
    p.notes[5 * Steps] = 1;
    p.notes[5 * Steps + 1] = 8;
    p.slides = 2;
    synth.reset();
    synth.apply(p);
    for (unsigned i = 0; i < 18; ++i)
        panelBlock();
    const auto early = panelBlock();
    check(synth.step() == 2 && early < 800, "slide retriggered oscillator");
    for (unsigned i = 0; i < 12; ++i)
        panelBlock();
    check(panelBlock() > 1500, "slide did not reach target pitch");
    p.play = false;
    synth.apply(p);
    check(synth.panelHz() == 0, "panel active after stop");

    p.play = true;
    p.notes[0] = 1;
    p.notes[2 * Steps + 1] = 1;
    p.notes[4 * Steps] = 1;
    p.notes[5 * Steps] = 6;
    synth.reset();
    synth.apply(p);
    const unsigned first = panelBlock();
    check(first > 1700 && panelBlock() < first, "kick pitch did not drop");
    bool bass = false;
    bool lead = false;
    for (unsigned i = 2; i < 18; ++i) {
        const auto hz = panelBlock();
        bass |= hz == 523;
        lead |= hz >= 1040;
    }
    check(bass && lead, "overlapping notes lost on panel");
    check(panelBlock() >= 2390, "hat transient lost on panel");
    // Every slice must contain material for the different repeat lengths.
    for (unsigned i = 0; i < Steps; ++i)
        p.notes[5 * Steps + i] = 1 + i % 8;
    p.resonance = 5;
    std::array<unsigned, 8> signatures{};
    for (int effect = 0; effect <= 7; ++effect) {
        p.effect = effect;
        synth.reset();
        synth.apply(p);
        unsigned digest = 17;
        for (unsigned i = 0; i < 450; ++i)
            digest = digest * 33 + panelBlock();
        for (int i = 0; i < effect; ++i)
            check(digest != signatures[i], "panel effect indistinguishable");
        signatures[effect] = digest;
    }
}

static void checkAcid() {
    Program p;
    p.play = p.acid = true;
    p.cutoff = -1;
    check(!p.valid(), "negative cutoff accepted");
    p.cutoff = 7;
    p.resonance = 8;
    check(!p.valid(), "invalid resonance accepted");
    p.resonance = 7;
    p.accents = 65536;
    check(!p.valid(), "invalid accent mask accepted");
    p.accents = 0;
    p.slides = -1;
    check(!p.valid(), "invalid slide mask accepted");
    p.slides = 0;
    p.notes[5 * Steps] = 1;
    p.notes[5 * Steps + 1] = 8;
    p.notes[5 * Steps + 2] = 3;
    p.bpm = 190;
    p.swing = 3;
    const auto full = fingerprint(p);
    check(synth.panelHz() == 0, "panel activated without opt-in");
    p.panel = true;
    check(full == fingerprint(p), "panel changed the recorded mix");
    p.accents = 1;
    check(full != fingerprint(p), "missing acid accent");
    p.accents = 0;
    p.slides = 2;
    check(full != fingerprint(p), "missing acid slide");
    p.slides = 0;
    p.cutoff = 0;
    check(full != fingerprint(p), "cutoff ignored");
    p.cutoff = 7;
    p.resonance = 0;
    check(full != fingerprint(p), "resonance ignored");
    p.accents = p.slides = 65535;
    p.drive = 3;
    p.resonance = 7;
    check(p.setPattern(std::string(96, '8')), "dense grid");
    fingerprint(p);
    checkPanel();
}

int main() {
    checkAcid();
    checkClock(80, 0);
    checkClock(140, 2);
    checkClock(190, 3);
    Program p;
    check(!p.setPattern("1"), "short pattern");
    check(!p.setPattern(std::string(96, '9')), "bad note");
    check(p.setPattern(std::string(96, '1')), "valid pattern");
    p.play = true;
    p.bpm = 0;
    check(!p.valid(), "bad tempo");
    p.bpm = 140;
    const auto normal = fingerprint(p);
    check(normal == fingerprint(p), "deterministic restart");
    std::array<unsigned, 8> effects{normal};
    for (int i = 1; i <= 7; ++i) {
        p.effect = i;
        effects[i] = fingerprint(p);
        for (int j = 0; j < i; ++j)
            check(effects[i] != effects[j], "distinct effects");
    }
    p.effect = 0;
    for (int i = 1; i <= 3; ++i) {
        p.shape = i;
        check(fingerprint(p) != normal, "wave shape");
        p.shape = 0;
        p.drive = i;
        const auto distorted = fingerprint(p);
        p.drive = 0;
        check(distorted != normal, "drive");
    }
    for (unsigned voice = 1; voice <= 6; ++voice) {
        p.play = false;
        p.trigger = voice;
        p.key = 8;
        fingerprint(p);
        p.trigger = 0;
        synth.apply(p);
        for (unsigned i = 0; i < Rate * 4; ++i)
            synth.next();
        check(synth.step() == 0 && synth.next() == 0, "stop and tail");
    }
    std::printf("Groove OK: 6 voices, 4 shapes, 7 effects, 192 swing steps, %zu bytes\n", sizeof(synth));
}
