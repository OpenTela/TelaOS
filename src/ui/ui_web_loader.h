#pragma once

#include "core/http.h"
#include "ui/ui_web_history.h"
#include "ui/ui_png.h"

namespace UI::WebView {

constexpr size_t maxReferences = 96;
enum class Kind { Image, Style, Script };

std::string_view trimUrl(std::string_view text);
P::String resourceUrl(std::string_view page, std::string_view href);

struct Resource {
    P::String url, bytes;
    Kind kind;
    lv_image_dsc_t image{};
    bool deferred = false, visible = false;
    const char* failure = nullptr;

    bool png() const {
        return validPng(bytes, 2048, 768 * 1024);
    }
};

// One in-flight navigation. Destroying it cancels the outstanding HTTP request.
// The previous document keeps its resources until the new page is ready.
class ResourceLoader {
public:
    enum class Result { Pending, Ready, Failed };

    ResourceLoader(bool scripts, bool localNetwork, std::string_view lang)
        : scripts(scripts), localNetwork(localNetwork), russian(lang.substr(0, 2) == "ru") {}

    bool start(const Page& page, const P::String* submission);
    Result poll();
    P::String error() const;
    void finish(Page& page);
    P::Array<Resource> takeResources() { return std::move(resources); }

    static const char* readFile(const P::String& root, Page& page);

private:
    enum class Phase { Document, Resources };
    enum class Pass { StylesAndScripts, Images };

    void discoverResources(std::string_view html);
    void discover(std::string_view html, Pass pass);
    bool receiveDocument();
    void receiveResource(Resource& item);
    Result requestNext();

    P::Ptr<Http::Request> request;
    P::String source, url;
    P::Array<Resource> resources;
    size_t cursor = 0, bytes = 0, eager = 0;
    bool scripts, localNetwork, russian;
    bool local = false, tooLarge = false;
    Phase phase = Phase::Document;
    bool restoringPost = false;
};

} // namespace UI::WebView
