// sim_window.h — SDL2 window for humans: shows the panel GRAM, mouse = finger.
#pragma once

#include "sim_fs_viewer.h"
#include "sim_keyboard.h"
#include "sim_panel.h"
#include "sim_scroll.h"

#include <deque>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct SDL_Window;
struct SDL_Renderer;
struct SDL_Texture;
struct SDL_KeyboardEvent;
union SDL_Event;

namespace Sim {

enum class WindowCommand {
    None, Open, Reload, Recent, Home, Screenshot, Exit, Board, Desktop, Scale,
    Smoothing, Fit, Fullscreen, About, ColorDepth, EmbeddedIcons, BrowseFiles, StorageStats, Edit, Scroll, Context
};

struct WindowAction {
    WindowCommand command = WindowCommand::None;
    int value = 0;
    std::filesystem::path path;
    EditInput edit;
    ScrollInput scroll;
    lv_point_t point{};
};

class Window {
public:
    bool open(Panel& panel, int zoom, const char* title);
    bool pump();     // handles SDL events; returns false when the window is closed
    bool pushKeyboard(bool text, std::string_view input);  // SDL events for robot scenarios
    void pushPointer(std::string_view command, int x, int y, float right, float down);
    void present();  // shows the GRAM if it changed
    void close();
    void post(WindowAction action);
    WindowAction nextAction();
    bool configurePanel(PanelConfig config, int zoom, bool desktop = false);
    int fitZoom(PanelConfig size) const;
    int maxScale(PanelConfig size, bool desktop = true) const;
    int backingScale() const;
    int desktopScale() const;
    bool fullscreen() const;
    bool toggleFullscreen();
    void refreshMenu(bool desktop, int scale, int colorBits, bool smoothing, std::optional<bool> embeddedIcons,
                     const std::vector<std::filesystem::path>& recent);
    std::filesystem::path chooseFile(bool save) const;
    void browseFiles();
    void showStorageStats();
    void report(const std::string& message) const;
    void about(const std::string& info) const;

private:
    int toolbarHeight() const;
    void syncTextInput(bool reposition = false);
    void commitText(std::string text);
    void setComposition(std::string text);
    bool editKey(const SDL_KeyboardEvent& event);
    void pointerEvent(const SDL_Event& event);
    void cancelPointer();
    void scrollAt(int x, int y, float right, float down, bool shortcut = false);
#ifndef _WIN32
    struct MenuItem {
        enum class Kind { Action, Heading, Divider };
        std::string label;
        WindowAction action;
        int submenu = 0;
        bool selected = false;
        Kind kind = Kind::Action;
    };

    static int menuRowHeight(const MenuItem& item);
    bool menuClick(int x, int y);
    void drawMenu();
    std::vector<MenuItem> menuItems() const;
    bool smoothing_ = true;
    int scale_ = 0;
    int colorBits_ = 0;
    std::optional<bool> embeddedIcons_;
    int submenu_ = 0;
    std::vector<std::filesystem::path> recent_;
#endif
    Panel* panel_ = nullptr;
    SDL_Window* win_ = nullptr;
    SDL_Renderer* ren_ = nullptr;
    SDL_Texture* tex_ = nullptr;
    FsViewer files_;
    FsStatsWindow storageStats_;
    int zoom_ = 1;
    bool desktop_ = false;
    int menuScale_ = 1;
    enum class Pointer { None, Mouse, Finger };
    Pointer pointer_ = Pointer::None;
    int64_t touchId_ = 0, fingerId_ = 0;
    int mouseX_ = -1, mouseY_ = -1;
    bool force_present_ = true;
    bool textWindowFocused_ = false;
    std::optional<InputBounds> inputBounds_;
    std::string composition_;
    std::deque<WindowAction> actions_;
};

}  // namespace Sim
