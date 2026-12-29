/**
 * Test: Lua Fetch
 * fetch() registration, BLE not connected handling, net.connected() function
 */
#include <cstdio>
#include <cstring>
#include <string>
#include "lvgl.h"
#include "lvgl_mock.h"
#include <vector>
#include "core/core.h"
#include "ble/ble_bridge.h"
#include "core/state_store.h"
#include "engines/lua/lua_engine.h"
#include "ble/http_frame.h"

extern "C" {
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
}

#define TEST(name) printf("  %-50s ", name); total++;
#define PASS() do { printf("✓\n"); passed++; } while(0)
#define FAIL(msg) printf("✗ %s\n", msg)

static bool checkRequestFrames(uint16_t mtu) {
    auto* server = NimBLEDevice::createServer();
    NimBLEConnInfo peer;
    server->mtu = mtu;
    // Windows can negotiate the MTU before the connection callback.
    server->callbacks->onMTUChange(mtu, peer);
    server->callbacks->onConnect(server, peer);
    static std::vector<std::string> frames;
    frames.clear();
    NimBLECharacteristic::onNotify = [](const uint8_t* data, size_t n, uint16_t handle) {
        frames.emplace_back(reinterpret_cast<const char*>(data), n);
        return handle == 1;
    };
    const char* request = R"({"method":"GET","webUrl":"https://www.lua.org/","publicOnly":true,"document":true})";
    const bool sent = BLEBridge::sendFetchPackets(request);
    server->callbacks->onDisconnect(server, peer, 0);
    NimBLECharacteristic::onNotify = nullptr;
    if (!sent || frames.empty())
        return false;
    const size_t capacity = mtu - 3;
    std::string json;
    for (size_t i = 0; i < frames.size(); ++i) {
        const auto& frame = frames[i];
        if (frame.size() > capacity)
            return false;
        if (frames.size() == 1) {
            json = frame;
            break;
        }
        const char* prefix = i + 1 == frames.size() ? "F!" : "F+";
        if (frame.size() <= 4 || frame.compare(0, 2, prefix))
            return false;
        const unsigned offset = uint8_t(frame[2]) | (uint8_t(frame[3]) << 8);
        if (offset != json.size())
            return false;
        json.append(frame, 4);
    }
    const bool single = frames.size() == 1;
    if (single != (json.size() <= capacity))
        return false;
    return json == request;
}

int main() {
    printf("=== Lua Fetch Tests ===\n\n");
    int passed = 0, total = 0;

    LvglMock::create_screen(240, 240);

    // Use full LuaEngine which registers fetch
    LuaEngine engine;
    engine.init();

    lua_State* L = engine.getLuaState();

    TEST("HTTP frames preserve binary data and reject gaps") {
        using Reply = BLEBridge::Reply;
        Reply reply;
        const P::String a("R+\1\0\0\0\0\0\0\0\310\0\1\0/\320", 16);
        const P::String b("R!\1\0\0\0\6\0\0\0\220\0\377", 13);
        const bool ok = reply.append(a) == Reply::Result::More &&
                        reply.append(b) == Reply::Result::Done &&
                        reply.status == 200 && reply.url == "/" &&
                        reply.data == P::String("\320\220\0\377", 4) &&
                        Reply{}.append(b) == Reply::Result::Invalid;
        if (ok)
            PASS();
        else
            FAIL("bad HTTP reassembly");
    }

    // === Registration ===
    printf("Registration:\n");

    TEST("fetch is function") {
        int err = luaL_dostring(L, "assert(type(fetch) == 'function')");
        if (err == 0) PASS(); else { FAIL(lua_tostring(L, -1)); lua_settop(L, 0); }
    }

    TEST("net.connected is function") {
        int err = luaL_dostring(L, "assert(type(net.connected) == 'function')");
        if (err == 0) PASS(); else { FAIL(lua_tostring(L, -1)); lua_settop(L, 0); }
    }

    // === BLE not connected ===
    printf("\nBLE not connected:\n");

    TEST("net.connected() returns false in mock") {
        int err = luaL_dostring(L, "assert(net.connected() == false)");
        if (err == 0) PASS(); else { FAIL(lua_tostring(L, -1)); lua_settop(L, 0); }
    }

    TEST("fetch with string URL — no crash when BLE down") {
        int err = luaL_dostring(L, "fetch('https://example.com')");
        if (err == 0) PASS(); else { FAIL(lua_tostring(L, -1)); lua_settop(L, 0); }
    }

    TEST("fetch with table — no crash when BLE down") {
        int err = luaL_dostring(L, "fetch({url='https://example.com', method='GET'})");
        if (err == 0) PASS(); else { FAIL(lua_tostring(L, -1)); lua_settop(L, 0); }
    }

    TEST("fetch with callback — receives error response") {
        int err = luaL_dostring(L,
            "local result = nil\n"
            "fetch('https://example.com', function(r)\n"
            "  result = r\n"
            "end)\n"
            "assert(result ~= nil, 'callback not called')\n"
            "assert(result.status == 0, 'status not 0: ' .. tostring(result.status))\n"
            "assert(result.ok == false, 'should not be ok')\n"
        );
        if (err == 0) PASS(); else { FAIL(lua_tostring(L, -1)); lua_settop(L, 0); }
    }

    TEST("fetch with table + callback — error response") {
        int err = luaL_dostring(L,
            "local result = nil\n"
            "fetch({url='https://example.com', method='POST', body='hello'}, function(r)\n"
            "  result = r\n"
            "end)\n"
            "assert(result ~= nil)\n"
            "assert(result.ok == false)\n"
        );
        if (err == 0) PASS(); else { FAIL(lua_tostring(L, -1)); lua_settop(L, 0); }
    }

    TEST("fetch without URL — no crash") {
        int err = luaL_dostring(L, "fetch({method='GET'})");
        if (err == 0) PASS(); else { FAIL(lua_tostring(L, -1)); lua_settop(L, 0); }
    }

    TEST("Web requests follow the current MTU across reconnects") {
        BLEBridge::init();
        const bool ok = checkRequestFrames(23) && checkRequestFrames(255) && checkRequestFrames(42);
        BLEBridge::deinit();
        if (ok)
            PASS();
        else
            FAIL("bad fetch notification or MTU");
    }

    engine.shutdown();

    // === Summary ===
    printf("\n");
    if (passed == total) {
        printf("=== ALL %d LUA FETCH TESTS PASSED ===\n", total);
        return 0;
    } else {
        printf("=== %d/%d LUA FETCH TESTS PASSED ===\n", passed, total);
        return 1;
    }
}
