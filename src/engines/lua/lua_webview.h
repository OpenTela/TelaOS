#pragma once

struct lua_State;
namespace LuaWebView {
void registerAll(lua_State* state);
void shutdown(lua_State* state);
}  // namespace LuaWebView
