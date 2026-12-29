#include "core/clipboard.h"
#include <cassert>
#include <cstdio>

class HostProbe : public Clipboard::Host {
public:
    bool writeText(const char* text) override {
        if (reject)
            return false;
        value = text;
        return true;
    }

    P::String readText() override { return value; }

    bool reject = false;
    P::String value;
};

int main() {
    Clipboard clipboard;
    assert(clipboard.readText().empty());
    P::String source = "Первая\nВторая";
    assert(clipboard.writeText(source));
    source.clear();
    assert(!clipboard.writeText(std::string_view("a\0b", 3)));
    assert(clipboard.readText() == "Первая\nВторая");

    HostProbe host;
    clipboard.attach(host);
    assert(clipboard.readText().empty());
    assert(clipboard.writeText("é Я"));
    assert(host.value == "é Я");
    host.value = "External";
    host.reject = true;
    assert(!clipboard.writeText("cancelled"));
    assert(clipboard.readText() == "External");
    std::puts("Clipboard OK");
}
