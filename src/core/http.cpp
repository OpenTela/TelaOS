#include "core/http.h"
#ifndef TELAOS_SIM
#include "ble/ble_bridge.h"
#include <lvgl.h>
#endif

namespace Http {
using Text = std::string_view;

Text origin(Text url) {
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

// Only a directly opened local address grants implicit access to its
// own origin. A name resolving to a private IP does not get this grant.
bool localAddress(Text url) {
    if (!valid(url))
        return false;
    const auto host = origin(url).substr(url.find("://") + 3);
    if (host == "[::1]" || host.substr(0, 6) == "[::1]:")
        return true;
    auto value = host.substr(0, host.find(':'));
    if (value == "localhost")
        return true;
    unsigned parts[4] = {};
    for (unsigned i = 0; i < 4; ++i) {
        const auto dot = value.find('.');
        if ((dot == value.npos) != (i == 3))
            return false;
        const auto part = value.substr(0, dot);
        if (part.empty() || part.size() > 3)
            return false;
        for (char c : part) {
            if (c < '0' || c > '9')
                return false;
            parts[i] = parts[i] * 10 + c - '0';
        }
        if (parts[i] > 255)
            return false;
        if (i < 3)
            value.remove_prefix(dot + 1);
    }
    const auto a = parts[0], b = parts[1];
    return a == 127 || a == 10 || (a == 172 && b >= 16 && b <= 31) || (a == 192 && b == 168);
}

bool sameOrigin(Text a, Text b) {
    return valid(a) && valid(b) && origin(a) == origin(b);
}

bool Request::fromDocument(Text page, Text target, bool allowLocal) {
    if (!valid(page) || !valid(target))
        return false;
    const bool mixed = page.substr(0, 6) == "https:" && target.substr(0, 5) == "http:";
    if (mixed)
        return false;
    publicOnly = !allowLocal;
    if (!sameOrigin(page, target))
        corsOrigin = P::String(origin(page));
    return true;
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
bool slowLink() { return true; }  // Requests and responses share the BLE link.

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
            if (response.size() <= maxBytes() && validUrl) {
                if (!finalUrl.empty())
                    url = finalUrl;
                status = code;
                body = response;
            }
            complete = true;
        }, redirects, publicOnly, corsOrigin, document);
    return token >= 0;
}

bool Request::poll() {
    return complete || !available() || lv_tick_get() - started >= 45000;
}
#endif
}  // namespace Http
