#include "core/http.h"
#ifndef TELAOS_SIM
#include "ble/ble_bridge.h"
#include <lvgl.h>
#endif

namespace Http {
using Text = std::string_view;

static Text origin(Text url) {
    const auto start = url.find("://");
    if (start == url.npos)
        return {};
    return url.substr(0, url.find_first_of("/?#", start + 3));
}

bool valid(Text url) {
    const bool web = url.substr(0, 7) == "http://" || url.substr(0, 8) == "https://";
    if (!web || url.size() > 1024)
        return false;
    for (unsigned char c : url) {
        if (c <= 32 || c == '\\' || c == 127)
            return false;
    }
    const auto host = origin(url).substr(url.find("://") + 3);
    return !host.empty() && host.find('@') == host.npos;
}

bool sameOrigin(Text a, Text b) {
    return valid(a) && valid(b) && origin(a) == origin(b);
}

P::String resolve(Text base, Text href) {
    if (valid(href))
        return P::String(href);
    if (!valid(base) || href.empty() || href.size() > 1024)
        return {};
    if (href.substr(0, 2) == "//")
        return P::String(base.substr(0, base.find(':') + 1)) + P::String(href);
    const auto first = href.substr(0, href.find_first_of("/?#"));
    if (first.find(':') != href.npos)
        return {};
    if (href.front() == '?' || href.front() == '#') {
        auto end = base.find_first_of(href.front() == '#' ? "#" : "?#");
        return P::String(base.substr(0, end)) + P::String(href);
    }
    const auto host = origin(base);
    base = base.substr(0, base.find_first_of("?#"));
    auto path = base.substr(host.size());
    if (path.empty() || href.front() == '/')
        return P::String(host) + (href.front() == '/' ? "" : "/") + P::String(href);
    return P::String(base.substr(0, base.rfind('/') + 1)) + P::String(href);
}

#ifndef TELAOS_SIM
bool available() { return BLEBridge::isConnected(); }

Request::~Request() {
    if (token >= 0)
        BLEBridge::cancelFetch(token);
}

bool Request::start(const P::String& address, const char* method, const char* data,
                    bool authorize, const char* format, const P::Array<P::String>& fields, bool redirects) {
    if (token >= 0 || !valid(address) || !available())
        return false;
    url = address;
    started = lv_tick_get();
    token = BLEBridge::sendFetchRequest(method, url.c_str(), data, authorize, format, fields,
        [this](int code, const P::String& response, const P::String& finalUrl) {
            const bool validUrl = finalUrl.empty() || valid(finalUrl);
            if (response.size() <= limit && validUrl) {
                if (!finalUrl.empty())
                    url = finalUrl;
                status = code;
                body = response;
            }
            complete = true;
        }, redirects);
    return token >= 0;
}

bool Request::poll() {
    return complete || !available() || lv_tick_get() - started >= 45000;
}
#endif
}  // namespace Http
