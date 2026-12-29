#include "engines/lua/lua_webview.h"
#include "ui/ui_webview.h"
#include "utils/log_config.h"
extern "C" {
#include "lua.h"
#include "lauxlib.h"
}

namespace LuaWebView {
namespace {
namespace Web = UI::WebView;
using Web::Command;
constexpr auto TAG = "LuaWebView";
lua_State* host = nullptr;

std::string_view argument(lua_State* L, int n) {
    size_t size = 0;
    const auto* text = luaL_checklstring(L, n, &size);
    return {text, size};
}

template <Command action>
int request(lua_State* L) {
    const auto id = argument(L, 1);
    constexpr bool hasData = action == Command::Load || action == Command::Html || action == Command::Post;
    const auto data = hasData ? argument(L, 2) : std::string_view{};
    lua_pushboolean(L, Web::request(id, action, data));
    return 1;
}

int setViewport(lua_State* L) {
    const auto id = argument(L, 1);
    const auto top = luaL_checkinteger(L, 2);
    const auto height = luaL_checkinteger(L, 3);
    const bool valid = top >= 0 && top <= 32767 && height > 0 && height <= 32767;
    lua_pushboolean(L, valid && Web::setViewport(id, top, height));
    return 1;
}

int setZoom(lua_State* L) {
    const auto id = argument(L, 1);
    const auto percent = luaL_checkinteger(L, 2);
    const bool valid = percent >= 75 && percent <= 200;
    lua_pushboolean(L, valid && Web::setZoom(id, percent));
    return 1;
}

int findText(lua_State* L) {
    const auto id = argument(L, 1);
    const auto text = argument(L, 2);
    const auto match = Web::findText(id, text, luaL_optinteger(L, 3, 1));
    lua_pushinteger(L, match.current);
    lua_pushinteger(L, match.count);
    return 2;
}

int info(lua_State* L) {
    const auto id = argument(L, 1);
    Web::Info result;
    if (!Web::info(id, result))
        return 0;
    lua_createtable(L, 0, 8);
    auto text = [L](const char* key, const P::String& value) {
        lua_pushlstring(L, value.data(), value.size());
        lua_setfield(L, -2, key);
    };
    auto flag = [L](const char* key, bool value) {
        lua_pushboolean(L, value);
        lua_setfield(L, -2, key);
    };
    text("url", result.url);
    text("title", result.title);
    text("error", result.error);
    flag("canGoBack", result.back);
    flag("canGoForward", result.forward);
    flag("loading", result.loading);
    flag("javascript", result.javascript);
    lua_pushinteger(L, result.zoom);
    lua_setfield(L, -2, "zoom");
    return 1;
}

// Registry table belongs to the current Lua state. Page data is passed as
// strings, never interpreted as a Lua expression or a function name.
int on(lua_State* L) {
    luaL_checkstring(L, 1);
    if (!lua_isnil(L, 2))
        luaL_checktype(L, 2, LUA_TFUNCTION);
    lua_getfield(L, LUA_REGISTRYINDEX, "TelaOS.webview");
    lua_pushvalue(L, 1);
    lua_pushvalue(L, 2);
    lua_rawset(L, -3);
    return 0;
}

void deliver(const char* id, const char* type, const P::String& value) {
    auto* L = host;
    if (!L)
        return;
    const auto top = lua_gettop(L);
    lua_getfield(L, LUA_REGISTRYINDEX, "TelaOS.webview");
    lua_getfield(L, -1, id);
    if (lua_isfunction(L, -1)) {
        lua_pushstring(L, type);
        lua_pushlstring(L, value.data(), value.size());
        if (lua_pcall(L, 2, 0, 0) != LUA_OK)
            LOG_E(Log::LUA, "WebView %s: %s", id, lua_tostring(L, -1));
    }
    lua_settop(L, top);
}

const luaL_Reg api[] = {
    {"load", request<Command::Load>}, {"loadHTML", request<Command::Html>},
    {"back", request<Command::Back>}, {"forward", request<Command::Forward>},
    {"reload", request<Command::Reload>}, {"stop", request<Command::Stop>},
    {"findText", findText},
    {"setViewport", setViewport},
    {"setZoom", setZoom},
    {"postMessage", request<Command::Post>}, {"info", info}, {"on", on}, {nullptr, nullptr}
};
}  // namespace

void registerAll(lua_State* L) {
    host = L;
    lua_newtable(L);
    lua_setfield(L, LUA_REGISTRYINDEX, "TelaOS.webview");
    luaL_newlib(L, api);
    lua_setglobal(L, "webview");
    Web::setListener(deliver);
}

void shutdown(lua_State* L) {
    if (host == L) {
        Web::setListener(nullptr);
        host = nullptr;
    }
}
}  // namespace LuaWebView
