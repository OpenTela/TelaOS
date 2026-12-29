#include "engines/lua/lua_synth.h"
#include "audio/groove_control.h"
#include <cstdio>
#include <cstdlib>
#include <string>
#include <filesystem>
#include <fstream>
#include <iterator>

extern "C" {
#include "lualib.h"
}

namespace {
void check(bool success, const char* message) {
    if (!success) {
        std::fprintf(stderr, "%s\n", message);
        std::exit(1);
    }
}

struct TestSpeaker final : Groove::Control {
    Groove::Engine engine;
    Groove::Program last;
    bool capturing = false;
    bool closed = false;
    unsigned updates = 0;
    unsigned hz = 0;
    bool hasPanel = true;
    unsigned level = 0;
    bool supportsTone() const override { return hasPanel; }
    unsigned panelHz() const override { return engine.panelHz(); }
    unsigned energy() const override { return level; }
    unsigned tone(unsigned next) override {
        const bool valid = next == 0 || (next >= 500 && next <= 3200);
        check(valid, "tone out of range");
        hz = next;
        return hz;
    }
    bool apply(const Groove::Program& program) override {
        ++updates;
        last = program;
        engine.apply(program);
        return true;
    }
    int position() const override { return engine.step(); }
    bool record(bool enabled) override {
        capturing = enabled;
        return true;
    }
    bool recording() const override { return capturing; }
    std::string_view filename() const override { return "/sd/G123ABCD.WAV"; }
    void close() override {
        tone(0);
        capturing = false;
        closed = true;
    }
};

void run(lua_State* state, const std::string& code) {
    const int result = luaL_dostring(state, code.c_str());
    if (result != LUA_OK)
        check(false, lua_tostring(state, -1));
}

void checkAcid(lua_State* state, TestSpeaker& speaker) {
    const unsigned before = speaker.updates;
    run(state, R"(
        assert(synth.acid == true)
        function sendProgram(...)
            local grid = string.rep("1000", 24)
            return synth.update(true, 148, 1, 3, 0, 0, 0, 1, grid, ...)
        end
        assert(not pcall(sendProgram, false))
        assert(not pcall(sendProgram, {panel=1}))
        assert(not pcall(sendProgram, {cutoff=1.5}))
        assert(not pcall(sendProgram, {slides={}}))
        assert(not sendProgram({cutoff=-1}))
        assert(not sendProgram({resonance=8}))
        assert(not sendProgram({accents=65536}))
        assert(not sendProgram({slides=-1}))
        assert(sendProgram({panel=true, cutoff=7, resonance=0, accents=32769, slides=65535}))
    )");
    check(speaker.updates == before + 1, "invalid ACID setting reached the driver");
    const auto& p = speaker.last;
    check(p.acid && p.panel && p.cutoff == 7 && p.resonance == 0, "ACID settings lost");
    check(p.accents == 32769 && p.slides == 65535, "16-step masks truncated");
    for (unsigned i = 0; i < 128; ++i)
        speaker.engine.next();
    speaker.level = 73;
    run(state, R"(
        assert(synth.record(true))
        local position, recording, hz, energy = synth.status()
        assert(select('#', synth.status()) == 4)
        assert(position == 1 and recording and hz >= 500 and hz <= 3136 and energy == 73)
        assert(synth.record(false))
        assert(sendProgram({}))
    )");
    check(p.acid && !p.panel && p.cutoff == 3 && p.resonance == 5, "ACID defaults");
    check(!p.accents && !p.slides, "empty settings retained masks");
    speaker.hasPanel = false;
    run(state, "assert(sendProgram({panel=true}))");
    check(p.acid && !p.panel, "panel enabled on unsupported hardware");
    speaker.hasPanel = true;
    speaker.level = 0;
    run(state, "assert(sendProgram(nil))");
    check(!p.acid && !p.panel, "nil did not restore normal mode");
    run(state, R"(
        assert(sendProgram({panel=true, accents=1, slides=2}))
        assert(sendProgram())
        local position, recording, hz, energy = synth.status()
        assert(position == 1 and not recording and hz == 0 and energy == 0)
    )");
    check(!p.acid && !p.panel && !p.accents && !p.slides, "legacy call retained ACID state");
}
}

int main() {
    static TestSpeaker speaker;
    speaker.engine.reset();
    lua_State* state = luaL_newstate();
    check(state != nullptr, "Lua state");
    luaL_openlibs(state);
    LuaSynth::registerAll(state, nullptr);
    run(state, "assert(synth == nil)");
    LuaSynth::registerAll(state, &speaker);
    run(state, R"(
        assert(synth.available)
        local grid = string.rep("1000", 24)
        assert(not synth.update(true, 0, 0, 1, 0, 0, 0, 1, grid))
        assert(not synth.update(true, 140, 2, 0, 8, 0, 1, 1, grid))
        assert(not synth.update(true, 140, 2, 0, 0, 0, 1, 1, "1"))
        assert(synth.update(true, 140, 2, 0, 0, 0, 1, 1, grid))
    )");
    check(speaker.updates == 1, "invalid messages reached the driver");
    for (int i = 0; i < 128; ++i)
        speaker.engine.next();
    run(state, "assert(synth.status()==1)");
    checkAcid(state, speaker);
    const auto testDir = std::filesystem::path(__FILE__).parent_path();
    const auto repo = testDir.parent_path().parent_path().parent_path();
    std::ifstream input(repo / "experiments/gryaz480/gryaz480.bax");
    check(input.good(), "instrument app not found");
    const std::string app(std::istreambuf_iterator<char>{input}, {});
    const auto tag = app.find("<script ");
    check(tag != std::string::npos, "missing app script");
    const auto start = app.find('>', tag) + 1;
    const auto end = app.find("</script>", start);
    run(state, "state={}\n" + app.substr(start, end-start));
    run(state, "play(); mode(); pad('3'); pollSynth()");
    check(speaker.last.play && speaker.last.effect == 3, "stutter");
    run(state, "pad('8'); mode(); selectTrack('6'); pad('7')");
    check(speaker.last.shape == 1 && speaker.last.trigger == 6, "FM preview");
    run(state, "record(); pollSynth(); assert(state.recText=='SAVE' and state.take=='/sd/G123ABCD.WAV')");
    run(state, "record(); pollSynth(); assert(state.recText=='REC' and state.lane==state.take)");
    check(speaker.hz == 0, "panel tone must be opt-in");
    run(state, "toggleTone(); pad('8'); pollSynth()");
    check(speaker.hz == 3136, "ACID key preview");
    run(state, "play(); pollSynth()");
    check(!speaker.last.play && !speaker.hz, "stop left panel tone active");
    run(state, "toggleTone(); pollSynth()");
    check(speaker.last.play && speaker.hz, "panel button must start playback");
    run(state, "toggleTone(); pollSynth()");
    check(speaker.last.play && !speaker.hz, "disabling tone must keep sequencer running");
    run(state, "assert(synth.record(true))");
    check(speaker.recording(), "recording did not start");
    LuaSynth::shutdown(state);
    check(speaker.closed && !speaker.recording(), "leaked audio session");
    run(state, R"(
        assert(not synth.record(true) and synth.tone(1000)==0)
        assert(not sendProgram({panel=true}))
        local position, recording, hz, energy = synth.status()
        assert(position == -1 and not recording and hz == 0 and energy == 0)
    )");
    lua_close(state);
    std::puts("Groove Lua OK");
}
