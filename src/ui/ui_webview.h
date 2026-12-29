#pragma once
#include "ui/ui_svg.h"

#include <lvgl.h>
#include "utils/psram_alloc.h"
#include <string_view>

class DynamicApp;
class Store;

namespace UI {
class Attrs;
namespace WebView {

struct View;

// Events from the same LVGL screen can belong to different documents.
class Scope {
public:
    explicit Scope(lv_event_t* event);
    explicit Scope(View* view);
    ~Scope();
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
private:
    DynamicApp* previous;
    Store* store;
};

void create(const Attrs& attrs, lv_obj_t* parent);
void process();
void clear();
int width();
int height();

// Navigation is deferred until the event and its script have returned.
enum class Command { Load, Html, Back, Forward, Reload, Stop, Post };
bool request(std::string_view id, Command command, std::string_view value = {});
struct Info {
    P::String url, title, error;
    bool back, forward, loading, javascript;
    int zoom = 100;
};
bool info(std::string_view id, Info& out);
bool setZoom(std::string_view id, int percent);
bool setViewport(std::string_view id, int top, int height);
struct TextMatch {
    int current = 0, count = 0;
};
TextMatch findText(std::string_view id, std::string_view text, int position);
using Listener = void (*)(const char* id, const char* type, const P::String& value);
void setListener(Listener callback);
bool remote();
P::String imageSource(const Attrs& attrs);
P::String pictureSource(std::string_view content);
P::String language();
bool bridgeAllowed();
bool localAllowed(std::string_view url);
const P::String* script(std::string_view href);
const P::String* stylesheet(std::string_view href);
lv_obj_t* webImage(lv_obj_t* parent, const P::String& src, const P::String& alt, int32_t& w, int32_t& h, Svg::ImageStyle fit);
bool follow(std::string_view href);
bool navigate(Command command);
P::String location();
bool message(std::string_view data);
bool isFrame(lv_obj_t* object);
bool present();
void attribute(lv_obj_t* object, std::string_view name, std::string_view value);
#ifdef TELAOS_SIM
void wheelScrolled(lv_obj_t* object, int before);
bool visibleImagesReady(lv_obj_t* frame);
void beginRelayout();
void endRelayout();
void appendInputs(lv_obj_t* frame, P::Array<lv_obj_t*>& fields);
lv_obj_t* find(std::string_view view, std::string_view element);
#endif

}  // namespace WebView
}  // namespace UI
