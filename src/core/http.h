#pragma once
#include "utils/psram_alloc.h"
#include <string_view>

namespace Http {
bool available();
bool slowLink();
bool valid(std::string_view url);
std::string_view origin(std::string_view url);
bool localAddress(std::string_view url);
P::String resolve(std::string_view base, std::string_view href);
bool sameOrigin(std::string_view a, std::string_view b);

// One owner per in-flight request. Destruction cancels without calling into a dead VM.
class Request {
public:
    Request() = default;
    Request(const Request&) = delete;
    ~Request();
    bool start(const P::String& address, const char* method = "GET", const char* data = nullptr,
               bool authorize = false, const char* format = nullptr,
               const P::Array<P::String>& fields = {}, bool redirects = true);
    bool poll();
    bool fromDocument(std::string_view page, std::string_view target, bool allowLocal);
    // Set by a WebView before starting the request. An empty origin
    // means the caller does not require CORS response permission.
    bool publicOnly = false;
    // Only top-level HTML may be reduced to a reading view. Resources
    // and script fetches retain their normal bound, including over BLE.
    bool document = false;
    P::String corsOrigin;
    static constexpr size_t limit = 256 * 1024;
    static constexpr size_t documentLimit = 1024 * 1024;
    size_t maxBytes() const { return document ? documentLimit : limit; }
    int status = 0;
    P::String url, body;

private:
#ifdef TELAOS_SIM
    struct Transfer;
    Transfer* transfer = nullptr;
#else
    int token = -1;
    uint32_t started = 0;
    bool complete = false;
#endif
};
}  // namespace Http
