#pragma once

#include "ui/ui_webview.h"

namespace UI::WebView {

constexpr size_t maxHtml = 256 * 1024;

class FormSnapshot {
public:
    bool empty() const { return fields.empty(); }
    void clear() { fields.clear(); }
    void capture();
    void restore() const;

private:
    struct Field {
        P::String key, type, text;
        int32_t value = 0;
        bool read(lv_obj_t* obj);
        void apply(lv_obj_t* obj) const;
    };
    template<class Visitor> static void visitFields(Visitor visit);
    static constexpr size_t maxFields = 32;
    P::Array<Field> fields;
};

class Page {
public:
    P::String url;
    FormSnapshot form;
    int32_t scroll = 0;
    bool local = false;
    bool fragmentStep = false, remembered = false;

    static Page fromHtml(std::string_view html) {
        Page page;
        page.url = "about:blank";
        page.source = Source::InlineHtml;
        page.markup = P::String(html);
        return page;
    }

    static Page fromPost(std::string_view url) {
        Page page;
        page.url = P::String(url);
        page.source = Source::Post;
        return page;
    }

    static bool isRemoteUrl(std::string_view address) {
        return address.substr(0, 7) == "http://" || address.substr(0, 8) == "https://";
    }

    bool isRemote() const { return isRemoteUrl(url); }
    std::string_view fragment() const {
        const auto hash = url.find('#');
        if (hash == url.npos)
            return {};
        return std::string_view(url).substr(hash + 1);
    }

    bool isPost() const { return source == Source::Post; }
    bool isInline() const { return source == Source::InlineHtml; }
    const P::String& html() const { return markup; }
    void setLoadedHtml(P::String&& html) { markup = std::move(html); }

    // Files and GET responses can be read again. Keep inline HTML and POST
    // replies even when empty: returning to a page must never resubmit a form.
    size_t retainedBytes() const { return keepsHtml() ? markup.size() : 0; }
    void releaseTransientHtml() {
        if (!keepsHtml())
            P::String{}.swap(markup);
    }

    Page atFragment(P::String address) const {
        Page step;
        step.url = std::move(address);
        step.source = source;
        if (keepsHtml())
            step.markup = markup;
        step.local = local;
        step.fragmentStep = true;
        return step;
    }

private:
    enum class Source : uint8_t { Url, InlineHtml, Post };
    bool keepsHtml() const { return source != Source::Url; }

    Source source = Source::Url;
    P::String markup;
};

// A failed or cancelled load must leave both the cursor and the forward branch intact.
class NavigationHistory {
public:
    bool empty() const { return pages.empty(); }
    bool canGoBack() const { return index > 0; }
    bool canGoForward() const { return index + 1 < pages.size(); }
    Page& current() { return pages[index]; }
    const Page& current() const { return pages[index]; }

    // A fragment jump can change the branch between queuing and processing a command.
    Page* destination(Command action) {
        const auto next = target(action);
        return next < pages.size() ? &pages[next] : nullptr;
    }

    bool commit(Command action) {
        const auto next = target(action);
        if (next >= pages.size())
            return false;
        index = next;
        return true;
    }

    // The later entry records whether this edge stays within the same document.
    bool withinDocument(Command action) const {
        if (action == Command::Back)
            return canGoBack() && current().fragmentStep;
        return action == Command::Forward && canGoForward() && pages[index + 1].fragmentStep;
    }

    void pushFragment(P::String url) {
        push(current().atFragment(std::move(url)));
    }

    void push(Page&& entry) {
        if (canGoForward())
            pages.resize(index + 1);
        pages.push_back(std::move(entry));
        // Inline HTML and POST responses share one budget. Each fits on its own.
        size_t bytes = pages.back().retainedBytes();
        size_t keep = pages.size() - 1;
        while (keep && pages.size() - keep < maxPages) {
            bytes += pages[keep - 1].retainedBytes();
            if (bytes > maxHtml)
                break;
            --keep;
        }
        pages.erase(pages.begin(), pages.begin() + keep);
        index = pages.size() - 1;
    }

private:
    size_t target(Command action) const {
        if (action == Command::Back && canGoBack())
            return index - 1;
        if (action == Command::Forward && canGoForward())
            return index + 1;
        return action == Command::Reload ? index : pages.size();
    }

    static constexpr size_t maxPages = 16;
    P::Array<Page> pages;
    size_t index = 0;
};

} // namespace UI::WebView
