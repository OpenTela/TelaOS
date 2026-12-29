#include "engines/lua/lua_synth.h"
#if TELA_SUPPORT_SYNTH
#include "audio/groove_instrument.h"
#include "hal/device.h"
#include <limits>

namespace LuaSynth {
namespace {
lua_State* owner = nullptr;
Groove::Control* control = nullptr;

int number(lua_State* state, int index) {
    const auto value = luaL_checkinteger(state, index);
    const bool fits = value >= 0 && value <= std::numeric_limits<int>::max();
    return fits ? static_cast<int>(value) : -1;
}

int setting(lua_State* state, const char* field, int fallback) {
    lua_getfield(state, 10, field);
    const int value = lua_isnil(state, -1) ? fallback : number(state, -1);
    lua_pop(state, 1);
    return value;
}

void readAcid(lua_State* state, Groove::Program& program) {
    luaL_checktype(state, 10, LUA_TTABLE);
    program.acid = true;
    program.cutoff = setting(state, "cutoff", program.cutoff);
    program.resonance = setting(state, "resonance", program.resonance);
    program.accents = setting(state, "accents", 0);
    program.slides = setting(state, "slides", 0);
    lua_getfield(state, 10, "panel");
    if (!lua_isnil(state, -1))
        luaL_checktype(state, -1, LUA_TBOOLEAN);
    const bool requested = lua_toboolean(state, -1);
    program.panel = requested && control && control->supportsTone();
    lua_pop(state, 1);
}

int update(lua_State* state) {
    Groove::Program program;
    luaL_checktype(state, 1, LUA_TBOOLEAN);
    program.play = lua_toboolean(state, 1);
    program.bpm = number(state, 2);
    program.swing = number(state, 3);
    program.drive = number(state, 4);
    program.effect = number(state, 5);
    program.shape = number(state, 6);
    program.trigger = number(state, 7);
    program.key = number(state, 8);
    size_t length = 0;
    const char* pattern = luaL_checklstring(state, 9, &length);
    if (!lua_isnoneornil(state, 10))
        readAcid(state, program);
    const bool valid = program.valid() && program.setPattern({pattern, length});
    const bool ready = control && owner == state && valid;
    lua_pushboolean(state, ready && control->apply(program));
    return 1;
}

int status(lua_State* state) {
    const bool available = control && owner == state;
    const int step = available ? control->position() : -1;
    lua_pushinteger(state, step);
    lua_pushboolean(state, available && control->recording());
    const auto hz = available ? control->panelHz() : 0;
    const auto energy = available ? control->energy() : 0;
    lua_pushinteger(state, hz);
    lua_pushinteger(state, energy);
    return 4;
}

int record(lua_State* state) {
    luaL_checktype(state, 1, LUA_TBOOLEAN);
    const bool enabled = lua_toboolean(state, 1);
    const bool ready = control && owner == state;
    const bool success = ready && control->record(enabled);
    lua_pushboolean(state, success);
    if (!success)
        return 1;
    const auto path = control->filename();
    const char* text = path.empty() ? "" : path.data();
    lua_pushlstring(state, text, path.size());
    return 2;
}

int tone(lua_State* state) {
    const int hz = number(state, 1);
    const bool ready = control && owner == state && hz >= 0;
    const unsigned actual = ready ? control->tone(hz) : 0;
    lua_pushinteger(state, actual);
    return 1;
}

const luaL_Reg methods[] = {
    {"update", update},
    {"status", status},
    {"record", record},
    {nullptr, nullptr}
};
}

void attach(lua_State* state) {
    auto* endpoint = Device::inst().audioOutput();
    if (!endpoint)
        return;
    static Groove::Instrument instrument(*endpoint);
    registerAll(state, &instrument);
}

void registerAll(lua_State* state, Groove::Control* instrument) {
    if (!instrument || owner)
        return;
    owner = state;
    control = instrument;
    luaL_newlib(state, methods);
    lua_pushboolean(state, true);
    lua_setfield(state, -2, "available");
    lua_pushboolean(state, true);
    lua_setfield(state, -2, "acid");
    lua_pushboolean(state, control->speaker());
    lua_setfield(state, -2, "speaker");
    if (control->supportsTone()) {
        lua_pushcfunction(state, tone);
        lua_setfield(state, -2, "tone");
    }
    lua_setglobal(state, "synth");
}

void shutdown(lua_State* state) {
    if (!owner || state != owner)
        return;
    owner = nullptr;
    control->close();
    control = nullptr;
}
} // namespace LuaSynth
#endif
