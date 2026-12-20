#include "engines/lua/lua_fetch.h"
#include "utils/log_config.h"
#include "core/http.h"
#include "ble/ble_bridge.h"
#include "utils/psram_json.h"




namespace LuaFetch {

static const char* TAG = "LuaFetch";
static const char* VERSION = "3.0.0";

struct Pending {
    P::Ptr<Http::Request> request;
    int callback;
    bool json;
};
static P::Array<Pending> queue;
static lua_State* g_luaState = nullptr;

#ifdef TELAOS_SIM
// The simulator's ArduinoJson compatibility header is a no-op.
bool decodeJson(lua_State* state, const P::String& value);
#else
// Helper: push ArduinoJson value to Lua stack
static void pushJsonToLua(lua_State* L, JsonVariantConst v) {
    if (v.isNull()) {
        lua_pushnil(L);
    } else if (v.is<bool>()) {
        lua_pushboolean(L, v.as<bool>());
    } else if (v.is<int>() || v.is<long>()) {
        lua_pushinteger(L, v.as<long>());
    } else if (v.is<float>() || v.is<double>()) {
        lua_pushnumber(L, v.as<double>());
    } else if (v.is<const char*>()) {
        lua_pushstring(L, v.as<const char*>());
    } else if (v.is<JsonObjectConst>()) {
        lua_newtable(L);
        JsonObjectConst obj = v.as<JsonObjectConst>();
        for (JsonPairConst kv : obj) {
            lua_pushstring(L, kv.key().c_str());
            pushJsonToLua(L, kv.value());
            lua_settable(L, -3);
        }
    } else if (v.is<JsonArrayConst>()) {
        lua_newtable(L);
        JsonArrayConst arr = v.as<JsonArrayConst>();
        int idx = 1;
        for (JsonVariantConst item : arr) {
            lua_pushinteger(L, idx++);
            pushJsonToLua(L, item);
            lua_settable(L, -3);
        }
    } else {
        lua_pushstring(L, v.as<std::string>().c_str());
    }
}

static bool decodeJson(lua_State* state, const P::String& value) {
    auto doc = PsramJsonDoc();
    if (deserializeJson(doc, value))
        return false;
    pushJsonToLua(state, doc.as<JsonVariantConst>());
    return true;
}
#endif

static int lua_fetch(lua_State* L) {
    const char* method = "GET";
    const char* url = nullptr;
    const char* body = nullptr;
    const char* format = nullptr;
    bool authorize = false;
    P::Array<P::String> fields;
    int callbackRef = LUA_NOREF;
    
    if (lua_isstring(L, 1)) {
        url = lua_tostring(L, 1);
        if (lua_isfunction(L, 2)) {
            lua_pushvalue(L, 2);
            callbackRef = luaL_ref(L, LUA_REGISTRYINDEX);
        }
    } else if (lua_istable(L, 1)) {
        lua_getfield(L, 1, "method");
        if (lua_isstring(L, -1)) method = lua_tostring(L, -1);
        lua_pop(L, 1);
        
        lua_getfield(L, 1, "url");
        if (lua_isstring(L, -1)) url = lua_tostring(L, -1);
        lua_pop(L, 1);
        
        lua_getfield(L, 1, "body");
        if (lua_isstring(L, -1)) body = lua_tostring(L, -1);
        lua_pop(L, 1);
        
        lua_getfield(L, 1, "authorize");
        if (lua_isboolean(L, -1)) authorize = lua_toboolean(L, -1);
        lua_pop(L, 1);
        
        lua_getfield(L, 1, "format");
        if (lua_isstring(L, -1)) format = lua_tostring(L, -1);
        lua_pop(L, 1);
        
        lua_getfield(L, 1, "fields");
        if (lua_istable(L, -1)) {
            int len = lua_rawlen(L, -1);
            for (int i = 1; i <= len; i++) {
                lua_rawgeti(L, -1, i);
                if (lua_isstring(L, -1)) {
                    fields.push_back(lua_tostring(L, -1));
                }
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);
        
        if (lua_isfunction(L, 2)) {
            lua_pushvalue(L, 2);
            callbackRef = luaL_ref(L, LUA_REGISTRYINDEX);
        }
    }
    
    if (!url || !Http::available() || queue.size() >= 4) {
        if (callbackRef != LUA_NOREF) {
            lua_rawgeti(L, LUA_REGISTRYINDEX, callbackRef);
            luaL_unref(L, LUA_REGISTRYINDEX, callbackRef);
            lua_newtable(L);
            lua_pushinteger(L, 0);
            lua_setfield(L, -2, "status");
            lua_pushstring(L, "Network unavailable");
            lua_setfield(L, -2, "error");
            lua_pushboolean(L, false);
            lua_setfield(L, -2, "ok");
            lua_call(L, 1, 0);
        }
        return 0;
    }
    auto request = P::create<Http::Request>();
    const bool ok = request && request->start(url, method, body, authorize, format, fields);
    if (!ok)
        request.reset();
    const bool json = format && std::string_view(format) == "json";
    queue.push_back({std::move(request), callbackRef, json});
    return 0;
}

void shutdown(lua_State* state) {
    if (g_luaState != state)
        return;
    g_luaState = nullptr;
    P::Array<Pending>().swap(queue);
}

void process() {
    for (size_t i = 0; i < queue.size(); ++i) {
        if (queue[i].request && !queue[i].request->poll())
            continue;
        auto item = std::move(queue[i]);
        queue.erase(queue.begin() + i);
        const int capturedRef = item.callback;
        if (!g_luaState || capturedRef == LUA_NOREF)
            return;
        auto* capturedL = g_luaState;
        const int status = item.request ? item.request->status : 0;
        const P::String empty;
        const auto& respBody = status ? item.request->body : empty;
        const bool parseAsJson = item.json;
        LOG_D(Log::LUA, "fetch callback: status=%d body=%d bytes", status, (int)respBody.length());

        lua_rawgeti(capturedL, LUA_REGISTRYINDEX, capturedRef);
        lua_newtable(capturedL);

        lua_pushinteger(capturedL, status);
        lua_setfield(capturedL, -2, "status");

        if (!parseAsJson || !decodeJson(capturedL, respBody))
            lua_pushlstring(capturedL, respBody.data(), respBody.size());
        lua_setfield(capturedL, -2, "body");

        lua_pushboolean(capturedL, status >= 200 && status < 300);
        lua_setfield(capturedL, -2, "ok");

        if (lua_pcall(capturedL, 1, 0, 0) != LUA_OK) {
            LOG_E(Log::LUA, "fetch callback error: %s", lua_tostring(capturedL, -1));
            lua_pop(capturedL, 1);
        }

        luaL_unref(capturedL, LUA_REGISTRYINDEX, capturedRef);
        return;
    }
}

// net.connected()
static int lua_net_connected(lua_State* L) {
    // Existing apps use this as a BLE indicator and to gate bridge credentials.
    const std::string_view transport(luaL_optstring(L, 1, "ble"));
    lua_pushboolean(L, transport == "http" ? Http::available() : BLEBridge::isConnected());
    return 1;
}

static const luaL_Reg net_lib[] = {
    {"fetch",     lua_fetch},
    {"connected", lua_net_connected},
    {nullptr, nullptr}
};

void registerAll(lua_State* L) {
    g_luaState = L;
    
    // net.* namespace
    luaL_newlib(L, net_lib);
    lua_setglobal(L, "net");
    
    // Alias: fetch()
    lua_register(L, "fetch", lua_fetch);
    
    LOG_I(Log::LUA, "LuaFetch v%s registered: net.* + fetch()", VERSION);
}

} // namespace LuaFetch
