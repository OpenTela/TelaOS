#pragma once

#include "utils/psram_alloc.h"

// A single UTF-8 item for the lifetime of the OS. An attached desktop owns
// the item itself so that changes made in other applications are visible.
class Clipboard {
public:
    class Host {
    public:
        virtual bool writeText(const char* text) = 0;
        virtual P::String readText() = 0;
    protected:
        ~Host() = default;
    };

    static Clipboard& system() {
        static Clipboard clipboard;
        return clipboard;
    }

    void attach(Host& host) { desktop = &host; }

    bool writeText(std::string_view text) {
        if (text.empty() || text.find('\0') != text.npos)
            return false;
        P::String next(text);
        if (desktop)
            return desktop->writeText(next.c_str());
        saved.swap(next);
        return true;
    }

    P::String readText() const {
        if (desktop)
            return desktop->readText();
        return saved;
    }

private:
    Host* desktop = nullptr;
    P::String saved;
};
