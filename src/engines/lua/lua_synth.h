#pragma once
#include "audio/audio_features.h"

extern "C" {
#include "lua.h"
#include "lauxlib.h"
}

namespace Groove { class Control; }

namespace LuaSynth {
#if TELA_SUPPORT_SYNTH
void attach(lua_State* state);
void registerAll(lua_State* state, Groove::Control* instrument);
void shutdown(lua_State* state);
#else
inline void attach(lua_State*) {}
inline void shutdown(lua_State*) {}
#endif
}
