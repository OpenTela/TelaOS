#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <netinet/in.h>
#include <sys/socket.h>
#endif
#include "core/http.h"
#include "sim_heap.h"
#include "sim_stack.h"
#include <curl/curl.h>
#include <string>
#include "engines/lua/lua_fetch.h"
#include "src/libs/thorvg/rapidjson/reader.h"

namespace Http {
namespace {
// Inspect the very socket address selected by curl, including on every
// redirect. A separate name lookup would allow DNS to change in between.
bool routable(const sockaddr& address) {
    if (address.sa_family == AF_INET6) {
        const auto& ip = reinterpret_cast<const sockaddr_in6&>(address).sin6_addr;
        const auto* p = reinterpret_cast<const uint8_t*>(&ip);
        const bool global = (p[0] & 0xe0) == 0x20;
        const bool tunnel = p[0] == 0x20 && (p[1] == 2 || (p[1] == 1 && p[2] == 0 && p[3] == 0));
        return global && !tunnel;
    }
    if (address.sa_family != AF_INET)
        return false;
    const auto& ip = reinterpret_cast<const sockaddr_in&>(address).sin_addr;
    const auto* p = reinterpret_cast<const uint8_t*>(&ip);
    const auto a = p[0], b = p[1];
    const bool local = !a || a == 10 || a == 127 || a >= 224 || (a == 169 && b == 254);
    const bool lan = (a == 172 && b >= 16 && b <= 31) || (a == 192 && (b == 168 || !b));
    const bool reserved = (a == 100 && b >= 64 && b < 128) || (a == 198 && (b == 18 || b == 19));
    return !local && !lan && !reserved;
}

curl_socket_t openPublic(void*, curlsocktype, curl_sockaddr* address) {
    if (!routable(address->addr))
        return CURL_SOCKET_BAD;
    return socket(address->family, address->socktype, address->protocol);
}
}  // namespace

struct Request::Transfer {
    CURLM* multi = curl_multi_init();
    CURL* easy = curl_easy_init();
    std::string bytes, address, origin;
    curl_slist* headers = nullptr;
    bool permission = false, seen = false;
    int status = 0;
    bool attached = false;
    size_t maxBytes = limit;

    ~Transfer() {
        if (attached)
            curl_multi_remove_handle(multi, easy);
        if (easy)
            curl_easy_cleanup(easy);
        if (multi)
            curl_multi_cleanup(multi);
        curl_slist_free_all(headers);
    }

    static size_t write(char* data, size_t size, size_t count, void* context) {
        auto& self = *static_cast<Transfer*>(context);
        auto& out = self.bytes;
        const size_t length = size * count;
        if (length > self.maxBytes - out.size())
            return 0;
        out.append(data, length);
        return length;
    }

    static size_t header(char* data, size_t size, size_t count, void* context) {
        auto& self = *static_cast<Transfer*>(context);
        const size_t length = size * count;
        const std::string_view line(data, length);
        if (line.substr(0, 5) == "HTTP/") {
            self.permission = self.seen = false;
            self.bytes.clear();
        }
        constexpr std::string_view key = "access-control-allow-origin:";
        if (length <= key.size() || self.origin.empty())
            return length;
        for (size_t i = 0; i < key.size(); ++i) {
            const char c = line[i];
            const char lower = (c >= 'A' && c <= 'Z') ? c + ('a' - 'A') : c;
            if (lower != key[i])
                return length;
        }
        auto value = line.substr(key.size());
        value.remove_suffix(value.size() - (value.find_last_not_of(" \t\r\n") + 1));
        while (!value.empty() && (value.front() == ' ' || value.front() == '\t'))
            value.remove_prefix(1);
        self.permission = !self.seen && (value == "*" || value == self.origin);
        self.seen = true;
        return length;
    }

    bool begin(const char* url, const char* data, bool redirects, const Request& owner) {
        maxBytes = owner.maxBytes();
        if (!easy || !multi)
            return false;
        if (owner.publicOnly) {
            // A proxy would hide the actual destination from the socket callback.
            curl_easy_setopt(easy, CURLOPT_PROXY, "");
            const auto code = curl_easy_setopt(easy, CURLOPT_OPENSOCKETFUNCTION, openPublic);
            if (code != CURLE_OK)
                return false;
        }
        if (!owner.corsOrigin.empty()) {
            origin = owner.corsOrigin.c_str();
            headers = curl_slist_append(nullptr, ("Origin: " + origin).c_str());
            if (!headers)
                return false;
            curl_easy_setopt(easy, CURLOPT_HTTPHEADER, headers);
        }
        curl_easy_setopt(easy, CURLOPT_HEADERFUNCTION, header);
        curl_easy_setopt(easy, CURLOPT_HEADERDATA, this);
        curl_easy_setopt(easy, CURLOPT_URL, url);
#if defined(_WIN32) && defined(CURLSSLOPT_NATIVE_CA)
        curl_easy_setopt(easy, CURLOPT_SSL_OPTIONS, long(CURLSSLOPT_NATIVE_CA));
#endif
        curl_easy_setopt(easy, CURLOPT_USERAGENT, "TelaOS/1");
        curl_easy_setopt(easy, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(easy, CURLOPT_CONNECTTIMEOUT_MS, 5000L);
        curl_easy_setopt(easy, CURLOPT_TIMEOUT_MS, 15000L);
        curl_easy_setopt(easy, CURLOPT_WRITEFUNCTION, write);
        curl_easy_setopt(easy, CURLOPT_WRITEDATA, this);
        curl_easy_setopt(easy, CURLOPT_ACCEPT_ENCODING, "");
        curl_easy_setopt(easy, CURLOPT_MAXREDIRS, 4L);
        const bool secure = std::string_view(url).substr(0, 6) == "https:";
#if LIBCURL_VERSION_NUM >= 0x075500
        const auto protocols = curl_easy_setopt(easy, CURLOPT_PROTOCOLS_STR, "http,https");
        const auto follow = curl_easy_setopt(easy, CURLOPT_REDIR_PROTOCOLS_STR, secure ? "https" : "http,https");
#else
        const long both = CURLPROTO_HTTP | CURLPROTO_HTTPS;
        const auto protocols = curl_easy_setopt(easy, CURLOPT_PROTOCOLS, both);
        const auto follow = curl_easy_setopt(easy, CURLOPT_REDIR_PROTOCOLS, secure ? CURLPROTO_HTTPS : both);
#endif
        if (protocols != CURLE_OK || follow != CURLE_OK)
            return false;
        curl_easy_setopt(easy, CURLOPT_FOLLOWLOCATION, redirects ? 1L : 0L);
        if (data)
            curl_easy_setopt(easy, CURLOPT_COPYPOSTFIELDS, data);
        attached = curl_multi_add_handle(multi, easy) == CURLM_OK;
        return attached;
    }

    bool poll() {
        int running = 0;
        if (curl_multi_perform(multi, &running) != CURLM_OK)
            return true;
        if (running)
            return false;
        int left = 0;
        auto* msg = curl_multi_info_read(multi, &left);
        const bool ok = msg && msg->msg == CURLMSG_DONE && msg->data.result == CURLE_OK;
        if (ok && (origin.empty() || permission)) {
            long code = 0;
            char* finalUrl = nullptr;
            curl_easy_getinfo(easy, CURLINFO_RESPONSE_CODE, &code);
            curl_easy_getinfo(easy, CURLINFO_EFFECTIVE_URL, &finalUrl);
            if (finalUrl && valid(finalUrl)) {
                address = finalUrl;
                status = static_cast<int>(code);
            }
        }
        return true;
    }
};

bool available() { return true; }
bool slowLink() { return false; }

Request::~Request() {
    if (!transfer)
        return;
    SimStack::onHost([&] {
        SimHeap::Host host;
        delete transfer;
    });
}

bool Request::start(const P::String& address, const char* method, const char* data,
                    bool authorize, const char*, const P::Array<P::String>& fields, bool redirects) {
    const std::string_view verb(method);
    const bool supported = (verb == "GET" || verb == "POST") && !authorize && fields.empty();
    if (transfer || !valid(address) || !supported)
        return false;
    bool ok = false;
    SimStack::onHost([&] {
        SimHeap::Host host;
        static const auto init = curl_global_init(CURL_GLOBAL_DEFAULT);
        if (init != CURLE_OK)
            return;
        transfer = new Transfer;
        const char* post = verb == "POST" ? (data ? data : "") : nullptr;
        ok = transfer->begin(address.c_str(), post, redirects, *this);
    });
    return ok;
}

bool Request::poll() {
    bool done = false;
    SimStack::onHost([&] {
        SimHeap::Host host;
        done = transfer->poll();
    });
    if (done && transfer->status) {
        status = transfer->status;
        url.assign(transfer->address.data(), transfer->address.size());
        body.assign(transfer->bytes.data(), transfer->bytes.size());
    }
    return done;
}
}  // namespace Http

namespace LuaFetch {
namespace {
// Iterative parsing keeps nesting off the firmware stack. Build only the Lua copy.
struct Decoder : rapidjson::BaseReaderHandler<rapidjson::UTF8<>, Decoder> {
    lua_State* state;
    int depth = 0;
    int indices[16]{};

    bool value() {
        if (!depth)
            return true;
        auto& index = indices[depth - 1];
        if (index < 0)
            lua_rawset(state, -3);
        else
            lua_rawseti(state, -2, ++index);
        return true;
    }
    bool open(int index) {
        if (depth >= 16 || !lua_checkstack(state, 4))
            return false;
        indices[depth++] = index;
        lua_newtable(state);
        return true;
    }
    bool StartObject() { return open(-1); }
    bool StartArray() { return open(0); }
    bool EndObject(rapidjson::SizeType) { --depth; return value(); }
    bool EndArray(rapidjson::SizeType) { --depth; return value(); }
    bool Null() { lua_pushnil(state); return value(); }
    bool Bool(bool v) { lua_pushboolean(state, v); return value(); }
    bool Int(int v) { return Int64(v); }
    bool Uint(unsigned v) { return Int64(v); }
    bool Int64(int64_t v) { lua_pushinteger(state, v); return value(); }
    bool Uint64(uint64_t v) { return v <= INT64_MAX ? Int64(v) : Double(v); }
    bool Double(double v) { lua_pushnumber(state, v); return value(); }
    bool Key(const char* v, rapidjson::SizeType n, bool) { lua_pushlstring(state, v, n); return true; }
    bool String(const char* v, rapidjson::SizeType n, bool) { lua_pushlstring(state, v, n); return value(); }
};
}  // namespace

bool decodeJson(lua_State* state, const P::String& value) {
    const int top = lua_gettop(state);
    Decoder decoder;
    decoder.state = state;
    rapidjson::Reader reader;
    rapidjson::StringStream stream(value.c_str());
    const bool parsed = reader.Parse<rapidjson::kParseIterativeFlag>(stream, decoder);
    if (parsed)
        return true;
    lua_settop(state, top);
    return false;
}
}  // namespace LuaFetch
