// sim_window.cpp — SDL2 presenter for the virtual panel.
#include "sim_window.h"
#include "ui/ui_shade.h"
#if __has_include("ui/ui_clipboard.h")
#include "ui/ui_clipboard.h"
#endif
#include "sim_host_path.h"
#include "sim_sdl_text.h"
#ifdef _WIN32
#include "sim_win_menu.h"
#endif

#include <SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

#if !defined(_WIN32) && !defined(__APPLE__)
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace Sim {
#ifdef __APPLE__
std::filesystem::path chooseMacFile(bool save);
#endif

namespace {

#ifdef __APPLE__
constexpr auto hostShortcut = KMOD_LGUI;
#else
constexpr auto hostShortcut = KMOD_LCTRL;
#endif

bool shortcutModifier(uint16_t modifiers) {
#ifdef __APPLE__
    return (modifiers & KMOD_GUI) != 0;
#else
    return (modifiers & KMOD_CTRL) != 0 && (modifiers & (KMOD_ALT | KMOD_MODE)) == 0;
#endif
}

bool wordModifier(uint16_t modifiers) {
#ifdef __APPLE__
    return (modifiers & KMOD_ALT) != 0;
#else
    return shortcutModifier(modifiers);
#endif
}

// Only offer application shortcuts that leave clipboard and simulator commands intact.
std::string_view applicationKey(const SDL_Keysym& key, bool editing) {
    const auto mods = key.mod & (KMOD_SHIFT | KMOD_CTRL | KMOD_ALT | KMOD_GUI | KMOD_MODE);
    if (!mods && key.sym == SDLK_ESCAPE)
        return "Escape";
    if (!mods && key.sym == SDLK_F5)
        return "F5";
    bool navigation = (mods & KMOD_ALT) && !(mods & ~KMOD_ALT);
#ifdef __APPLE__
    navigation = navigation && !editing;  // Option+arrow edits by word.
#else
    (void)editing;
#endif
    if (navigation && key.sym == SDLK_LEFT)
        return "Alt+Left";
    if (navigation && key.sym == SDLK_RIGHT)
        return "Alt+Right";
    const bool unsupportedModifiers = !shortcutModifier(mods) || (mods & (KMOD_ALT | KMOD_SHIFT | KMOD_MODE));
    if (unsupportedModifiers)
        return {};
    switch (key.sym) {
        case SDLK_l: return "Shortcut+L";
        case SDLK_f: return "Shortcut+F";
        case SDLK_1: return "Shortcut+1";
        case SDLK_2: return "Shortcut+2";
#ifdef __APPLE__
        case SDLK_LEFTBRACKET: return "Alt+Left";
        case SDLK_RIGHTBRACKET: return "Alt+Right";
#endif
        default: return {};
    }
}

}  // namespace

#ifdef _WIN32
int Window::toolbarHeight() const { return 0; }
#endif

bool Window::open(Panel& panel, int zoom, const char* title) {
    panel_ = &panel;
    zoom_ = zoom < 1 ? 1 : zoom;
#ifdef _WIN32
    // This SDL window has a native menu bar and uses the Win32 access keys.
    SDL_SetHint("SDL_WINDOWS_ENABLE_MENU_MNEMONICS", "1");
#endif
    SDL_SetHint(SDL_HINT_IME_SHOW_UI, "1");
    // Keep indirect trackpads in mouse/scroll mode. The main panel handles
    // direct fingers itself and ignores their SDL_TOUCH_MOUSEID copies.
    SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "0");
#if SDL_VERSION_ATLEAST(2, 0, 22)
    SDL_SetHint(SDL_HINT_IME_SUPPORT_EXTENDED_TEXT, "1");
#endif
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        std::fprintf(stderr, "[sim] SDL_Init failed: %s\n", SDL_GetError());
        return false;
    }
    connectClipboard();
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");  // nearest: crisp pixels when zoomed
    uint32_t flags = SDL_WINDOW_SHOWN;
#ifdef __APPLE__
    flags |= SDL_WINDOW_ALLOW_HIGHDPI;
#endif
    win_ = SDL_CreateWindow(title, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                            panel.width() * zoom_, panel.height() * zoom_, flags);
    if (!win_) {
        std::fprintf(stderr, "[sim] SDL_CreateWindow failed: %s\n", SDL_GetError());
        return false;
    }
    ren_ = SDL_CreateRenderer(win_, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!ren_) ren_ = SDL_CreateRenderer(win_, -1, SDL_RENDERER_SOFTWARE);
    if (!ren_) {
        std::fprintf(stderr, "[sim] SDL_CreateRenderer failed: %s\n", SDL_GetError());
        return false;
    }
    if (!configurePanel(panel.config(), zoom_))
        return false;
    textWindowFocused_ = (SDL_GetWindowFlags(win_) & SDL_WINDOW_INPUT_FOCUS) != 0;
    // SDL can collect the click and the first characters in the same poll,
    // before LVGL has focused the field. Only commit text to a focused editor.
    if (textWindowFocused_)
        SDL_StartTextInput();
    else
        SDL_StopTextInput();
#ifdef _WIN32
    nativeMenuAttach(win_, *this);
#endif
    SDL_RendererInfo info{};
    SDL_GetRendererInfo(ren_, &info);
    std::printf("[sim] window %dx%d (zoom %d), SDL video '%s', renderer '%s'\n",
                panel.width() * zoom_, panel.height() * zoom_, zoom_, SDL_GetCurrentVideoDriver(),
                info.name);
    return true;
}

void Window::setComposition(std::string text) {
    if (composition_ != text) {
        composition_ = std::move(text);
        force_present_ = true;
    }
}

void Window::commitText(std::string text) {
    if (!textWindowFocused_ || text.empty())
        return;
#ifndef _WIN32
    if (submenu_)
        return;
#endif
    if (!inputBounds_ && !hasDefaultInput() && !hasKeyButtons())
        return;
    setComposition({});
    post({WindowCommand::Edit, 0, {}, {EditKey::Text, false, false, std::move(text)}});
}

void Window::syncTextInput(bool reposition) {
    auto bounds = textWindowFocused_ ? keyboardInputBounds() : std::nullopt;
    if (bounds == inputBounds_ && !reposition)
        return;
    const bool leftField = inputBounds_ && (!bounds || inputBounds_->field != bounds->field);
    if (leftField && !composition_.empty()) {
#if SDL_VERSION_ATLEAST(2, 0, 22)
        SDL_ClearComposition();
#endif
        setComposition({});
    }
    inputBounds_ = bounds;
    if (!bounds)
        return;
    int x = bounds->x * zoom_;
    int y = (bounds->y + toolbarHeight()) * zoom_;
    int right = x + bounds->width * zoom_;
    int bottom = y + bounds->height * zoom_;
#if SDL_VERSION_ATLEAST(2, 0, 18)
    SDL_RenderLogicalToWindow(ren_, bounds->x, bounds->y + toolbarHeight(), &x, &y);
    SDL_RenderLogicalToWindow(ren_, bounds->x + bounds->width,
                              bounds->y + bounds->height + toolbarHeight(), &right, &bottom);
#endif
    const SDL_Rect candidate{x, y, std::max(1, right - x), std::max(1, bottom - y)};
    SDL_SetTextInputRect(&candidate);
}

bool Window::editKey(const SDL_KeyboardEvent& event) {
    if (!composition_.empty())
        return true;  // Leave navigation, Enter and Escape to the host IME while it is composing.
    const auto sym = event.keysym.sym;
    bool editing = inputBounds_.has_value() || Shade::instance().isOpen();
#if __has_include("ui/ui_clipboard.h")
    editing |= UI::ClipboardMenu::active();
#endif
    if (!editing && sym != SDLK_TAB) {
        const bool buttonKey = sym == SDLK_RETURN || sym == SDLK_KP_ENTER ||
                               sym == SDLK_DELETE || sym == SDLK_BACKSPACE;
        const bool directEdit = sym == SDLK_BACKSPACE || (sym == SDLK_v && shortcutModifier(event.keysym.mod));
        const bool accepted = (buttonKey && hasKeyButtons()) || (directEdit && hasDefaultInput());
        if (!textWindowFocused_ || !accepted)
            return false;
    }
    const bool modifiedTab = sym == SDLK_TAB && (event.keysym.mod & (KMOD_CTRL | KMOD_ALT | KMOD_GUI));
    if (modifiedTab)
        return false;

    WindowAction action{WindowCommand::Edit};
    auto& edit = action.edit;
    const bool shortcut = shortcutModifier(event.keysym.mod);
    edit.shift = (event.keysym.mod & KMOD_SHIFT) != 0;
    edit.word = wordModifier(event.keysym.mod);
    switch (sym) {
        case SDLK_LEFT: edit.key = EditKey::Left; break;
        case SDLK_RIGHT: edit.key = EditKey::Right; break;
        case SDLK_UP: edit.key = EditKey::Up; break;
        case SDLK_DOWN: edit.key = EditKey::Down; break;
        case SDLK_HOME: edit.key = EditKey::Home; break;
        case SDLK_END: edit.key = EditKey::End; break;
        case SDLK_BACKSPACE: edit.key = EditKey::Backspace; break;
        case SDLK_DELETE: edit.key = EditKey::Delete; break;
        case SDLK_RETURN:
        case SDLK_KP_ENTER:
            if (event.repeat)
                return true;
            edit.key = EditKey::Enter;
            edit.word = shortcut;
            break;
        case SDLK_ESCAPE: edit.key = EditKey::Cancel; break;
        case SDLK_TAB: edit.key = EditKey::Tab; break;
        case SDLK_a:
        case SDLK_c:
        case SDLK_x:
        case SDLK_v:
            if (!shortcut)
                return false;
            if (sym == SDLK_v)
                edit.key = EditKey::Paste;
            else if (sym == SDLK_a)
                edit.key = EditKey::SelectAll;
            else
                edit.key = sym == SDLK_c ? EditKey::Copy : EditKey::Cut;
            break;
        default:
            return false;
    }
#ifdef __APPLE__
    if (shortcut && sym == SDLK_LEFT)
        edit.key = EditKey::Home;
    if (shortcut && sym == SDLK_RIGHT)
        edit.key = EditKey::End;
#endif
    post(std::move(action));
    return true;
}

bool Window::pushKeyboard(bool text, std::string_view input) {
    if (!win_)
        return false;
    const auto id = SDL_GetWindowID(win_);
    // The dummy video driver has no desktop focus manager.
    const bool needsDummyFocus = std::string_view(SDL_GetCurrentVideoDriver()) == "dummy" && !textWindowFocused_;
    if (needsDummyFocus) {
        // Text commits below are synchronous and would overtake a queued focus event.
        textWindowFocused_ = true;
        syncTextInput();
    }
    if (text) {
        // Use the SDL_TEXTINPUT commit handler directly: SDL2-compat can crash on pushed text events.
        commitText(std::string(input));
        return true;
    }
    SDL_Event event{};
    event.key.type = SDL_KEYDOWN;
    event.key.windowID = id;
    event.key.state = SDL_PRESSED;
    for (auto split = input.find('+'); split != std::string_view::npos; split = input.find('+')) {
        const auto modifier = input.substr(0, split);
        if (modifier == "Ctrl")
            event.key.keysym.mod |= KMOD_LCTRL;
        else if (modifier == "Alt")
            event.key.keysym.mod |= KMOD_LALT;
        else if (modifier == "Shift")
            event.key.keysym.mod |= KMOD_LSHIFT;
        else if (modifier == "Shortcut")
            event.key.keysym.mod |= hostShortcut;
        else
            return false;
        input.remove_prefix(split + 1);
    }
    event.key.keysym.sym = SDL_GetKeyFromName(std::string(input).c_str());
    return event.key.keysym.sym != SDLK_UNKNOWN && SDL_PushEvent(&event) == 1;
}

void Window::cancelPointer() {
    if (pointer_ != Pointer::None)
        panel_->cancelTouch();
    pointer_ = Pointer::None;
    mouseX_ = mouseY_ = -1;
}

void Window::scrollAt(int x, int y, float right, float down, bool shortcut) {
    const bool outside = x < 0 || y < 0 || x >= panel_->width() || y >= panel_->height();
    if (outside || pointer_ != Pointer::None)
        return;
#ifndef _WIN32
    if (submenu_)
        return;
#endif
    WindowAction action{WindowCommand::Scroll};
    action.scroll = {x, y, right, down, SDL_GetTicks(), shortcut};
    post(std::move(action));
}

void Window::pointerEvent(const SDL_Event& ev) {
    const auto id = SDL_GetWindowID(win_);
    const int bar = toolbarHeight();
    if (ev.type == SDL_MOUSEWHEEL) {
        const auto& wheel = ev.wheel;
        if (wheel.windowID != id || wheel.which == SDL_TOUCH_MOUSEID)
            return;
        float right = wheel.x, down = -wheel.y;
#if SDL_VERSION_ATLEAST(2, 0, 18)
        if (wheel.preciseX || wheel.preciseY) {
            right = wheel.preciseX;
            down = -wheel.preciseY;
        }
#endif
        // SDL already applied the user's scrolling direction. Flipping again
        // would undo natural scrolling on trackpads.
        if (!right && (SDL_GetModState() & KMOD_SHIFT))
            std::swap(right, down);
        if (mouseX_ < 0) {
            int x, y;
            SDL_GetMouseState(&x, &y);
#if SDL_VERSION_ATLEAST(2, 0, 18)
            float lx, ly;
            SDL_RenderWindowToLogical(ren_, x, y, &lx, &ly);
            mouseX_ = static_cast<int>(lx);
            mouseY_ = static_cast<int>(ly);
#else
            mouseX_ = x / zoom_;
            mouseY_ = y / zoom_;
#endif
        }
        scrollAt(mouseX_, mouseY_ - bar, right, down);
        return;
    }

    const bool finger = ev.type == SDL_FINGERDOWN || ev.type == SDL_FINGERMOTION || ev.type == SDL_FINGERUP;
    const bool start = ev.type == SDL_MOUSEBUTTONDOWN || ev.type == SDL_FINGERDOWN;
    const bool end = ev.type == SDL_MOUSEBUTTONUP || ev.type == SDL_FINGERUP;
    const auto source = finger ? Pointer::Finger : Pointer::Mouse;
    int x, y;
    if (finger) {
        const auto& f = ev.tfinger;
        const bool otherWindow = f.windowID ? f.windowID != id : SDL_GetMouseFocus() != win_;
        if (otherWindow || f.touchId == SDL_MOUSE_TOUCHID)
            return;
        if (start) {
            const auto type = SDL_GetTouchDeviceType(f.touchId);
            const bool indirect = type == SDL_TOUCH_DEVICE_INDIRECT_ABSOLUTE || type == SDL_TOUCH_DEVICE_INDIRECT_RELATIVE;
            if (indirect)
                return;
        } else if (touchId_ != f.touchId || fingerId_ != f.fingerId) {
            return;
        }
        // SDL_RenderSetLogicalSize filters mouse coordinates and normalizes
        // finger coordinates to the same viewport, including the toolbar.
        x = static_cast<int>(std::clamp(f.x, 0.f, 1.f) * (panel_->width() - 1) + 0.5f);
        y = static_cast<int>(std::clamp(f.y, 0.f, 1.f) * (panel_->height() + bar - 1) + 0.5f);
    } else {
        const bool motion = ev.type == SDL_MOUSEMOTION;
        const auto which = motion ? ev.motion.which : ev.button.which;
        const auto window = motion ? ev.motion.windowID : ev.button.windowID;
        if (window != id || which == SDL_TOUCH_MOUSEID)
            return;
        if (start && ev.button.button == SDL_BUTTON_RIGHT) {
            if (pointer_ == Pointer::None && ev.button.y >= bar) {
                WindowAction action{WindowCommand::Context};
                action.point = {ev.button.x, ev.button.y - bar};
                post(std::move(action));
            }
            return;
        }
        if (!motion && ev.button.button != SDL_BUTTON_LEFT)
            return;
        x = mouseX_ = motion ? ev.motion.x : ev.button.x;
        y = mouseY_ = motion ? ev.motion.y : ev.button.y;
    }
    if (start) {
        if (pointer_ != Pointer::None)
            return;
        const bool outside = x < 0 || y < 0 || x >= panel_->width() || y >= panel_->height() + bar;
        if (outside)
            return;
#ifndef _WIN32
        if (menuClick(x / menuScale_, y / menuScale_))
            return;
#endif
        pointer_ = source;
        if (finger) {
            touchId_ = ev.tfinger.touchId;
            fingerId_ = ev.tfinger.fingerId;
        }
    }
    if (pointer_ != source)
        return;
    panel_->touch(x, y - bar, !end);
    if (end)
        pointer_ = Pointer::None;
}

void Window::pushPointer(std::string_view command, int x, int y, float right, float down) {
    const auto id = SDL_GetWindowID(win_);
    y += toolbarHeight();
    SDL_Event event{};
    if (command == "focusout" || command == "focusin") {
        event.window.type = SDL_WINDOWEVENT;
        event.window.windowID = id;
        event.window.event = command == "focusout" ? SDL_WINDOWEVENT_FOCUS_LOST : SDL_WINDOWEVENT_FOCUS_GAINED;
        SDL_PushEvent(&event);
    } else if (command == "wheel") {
        event.motion.type = SDL_MOUSEMOTION;
        event.motion.windowID = id;
        event.motion.x = x;
        event.motion.y = y;
        pointerEvent(event);
        event = {};
        event.wheel.type = SDL_MOUSEWHEEL;
        event.wheel.windowID = id;
        event.wheel.x = static_cast<int>(right);
        event.wheel.y = -static_cast<int>(down);
#if SDL_VERSION_ATLEAST(2, 0, 18)
        event.wheel.preciseX = right;
        event.wheel.preciseY = -down;
#endif
        pointerEvent(event);
    } else if (command == "finger") {
        event.tfinger.type = SDL_FINGERDOWN;
        event.tfinger.windowID = id;
        event.tfinger.x = static_cast<float>(x) / std::max(1, panel_->width() - 1);
        event.tfinger.y = static_cast<float>(y) / std::max(1, panel_->height() + toolbarHeight() - 1);
        pointerEvent(event);
        event.tfinger.type = SDL_FINGERUP;
        pointerEvent(event);
    } else {
        event.button.type = SDL_MOUSEBUTTONDOWN;
        event.button.windowID = id;
        event.button.button = command == "rightclick" ? SDL_BUTTON_RIGHT : SDL_BUTTON_LEFT;
        event.button.x = x;
        event.button.y = y;
        if (command != "mouseup")
            pointerEvent(event);
        event.button.type = SDL_MOUSEBUTTONUP;
        if (command != "mousedown")
            pointerEvent(event);
    }
}

bool Window::pump() {
    const auto windowId = SDL_GetWindowID(win_);
    syncTextInput();
    SDL_Event ev;
    // Leave subsequent events in SDL's queue until LVGL processes the click.
    // A key must neither miss its new field nor reach the previous one.
    while (!panel_->releasePending() && SDL_PollEvent(&ev)) {
        if (files_.handle(ev) || storageStats_.handle(ev))
            continue;
        switch (ev.type) {
            case SDL_QUIT:
                return false;
            case SDL_KEYDOWN: {
                if (ev.key.windowID != 0 && ev.key.windowID != windowId)
                    break;
#ifndef _WIN32
                if (submenu_ && ev.key.keysym.sym == SDLK_ESCAPE) {
                    submenu_ = 0;
                    force_present_ = true;
                    break;
                }
#endif
                const bool cycle = ev.key.keysym.sym == SDLK_TAB && (ev.key.keysym.mod & KMOD_CTRL);
                if (cycle && composition_.empty()) {
                    const bool previous = ev.key.keysym.mod & KMOD_SHIFT;
                    scrollAt(panel_->width() / 2, panel_->height() / 2, previous ? -1.f : 1.f, 0, true);
                    break;
                }
                const auto binding = applicationKey(ev.key.keysym, inputBounds_.has_value());
                bool allowApp = textWindowFocused_ && composition_.empty() && !Shade::instance().isOpen();
#if __has_include("ui/ui_clipboard.h")
                allowApp = allowApp && !UI::ClipboardMenu::active();
#endif
                if (allowApp && !binding.empty() && hasShortcut(binding)) {
                    if (!ev.key.repeat)
                        post({WindowCommand::Edit, 0, {}, {EditKey::Shortcut, false, false, std::string(binding)}});
                    return true;
                }
                if (editKey(ev.key)) {
                    if (!inputBounds_ || ev.key.keysym.sym == SDLK_TAB)
                        return true;  // Apply the shortcut or focus change before polling text.
                    break;
                }
                if (!ev.key.repeat && ev.key.keysym.sym == SDLK_ESCAPE) {
                    if (!fullscreen())
                        return false;
                    post({WindowCommand::Fullscreen});
                }
                if (!ev.key.repeat && ev.key.keysym.sym == SDLK_F11)
                    post({WindowCommand::Fullscreen});
                if (!ev.key.repeat && shortcutModifier(ev.key.keysym.mod)) {
                    if (ev.key.keysym.sym == SDLK_o)
                        post({WindowCommand::Open});
                    if (ev.key.keysym.sym == SDLK_r)
                        post({WindowCommand::Reload});
                }
                break;
            }
            case SDL_TEXTINPUT:
                if (ev.text.windowID == windowId) {
                    commitText(ev.text.text);
                    // Identical button callbacks in one firmware turn are deduplicated.
                    if (!inputBounds_ && !actions_.empty())
                        return true;
                }
                break;
            case SDL_TEXTEDITING:
                if (ev.edit.windowID == windowId && inputBounds_)
                    setComposition(ev.edit.text);
                break;
#if SDL_VERSION_ATLEAST(2, 0, 22)
            case SDL_TEXTEDITING_EXT:
                if (ev.editExt.windowID == windowId && inputBounds_)
                    setComposition(ev.editExt.text ? ev.editExt.text : "");
                SDL_free(ev.editExt.text);
                break;
#endif
            case SDL_WINDOWEVENT: {
                if (ev.window.windowID != windowId)
                    break;
                if (ev.window.event == SDL_WINDOWEVENT_CLOSE) return false;
                if (ev.window.event == SDL_WINDOWEVENT_EXPOSED) force_present_ = true;
                const bool movedOrResized = ev.window.event == SDL_WINDOWEVENT_MOVED ||
                                            ev.window.event == SDL_WINDOWEVENT_SIZE_CHANGED;
                if (movedOrResized)
                    syncTextInput(true);
                if (ev.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
                    textWindowFocused_ = true;
                    SDL_StartTextInput();
                    syncTextInput();
                }
                if (ev.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
                    textWindowFocused_ = false;
                    SDL_StopTextInput();
                    syncTextInput();
                    cancelPointer();
                }
                if (ev.window.event == SDL_WINDOWEVENT_LEAVE) {
                    const bool captured = SDL_GetWindowFlags(win_) & SDL_WINDOW_MOUSE_CAPTURE;
                    if (pointer_ == Pointer::Mouse && !captured)
                        cancelPointer();
                    mouseX_ = mouseY_ = -1;
                }
                break;
            }
            case SDL_DROPFILE:
                if (ev.drop.windowID == windowId)
                    post({WindowCommand::Open, 0, hostPath(ev.drop.file)});
                SDL_free(ev.drop.file);
                break;
            case SDL_MOUSEBUTTONDOWN:
            case SDL_MOUSEBUTTONUP:
            case SDL_MOUSEMOTION:
            case SDL_MOUSEWHEEL:
            case SDL_FINGERDOWN:
            case SDL_FINGERMOTION:
            case SDL_FINGERUP:
                pointerEvent(ev);
                break;
            default:
                break;
        }
    }
    return true;
}

void Window::present() {
    if (!panel_->takeDirty() && !force_present_) return;
    force_present_ = false;
    SDL_UpdateTexture(tex_, nullptr, panel_->gram(), panel_->pitch());
    SDL_RenderClear(ren_);
    const SDL_Rect frame{0, toolbarHeight(), panel_->width(), panel_->height()};
    // Backlight is a property of the panel, not of its pixels or desktop menu.
    const auto brightness = panel_->brightness();
    SDL_SetTextureColorMod(tex_, brightness, brightness, brightness);
    SDL_RenderCopy(ren_, tex_, nullptr, &frame);
    if (inputBounds_ && !composition_.empty()) {
        const int x = std::clamp(inputBounds_->x, 0, std::max(0, frame.w - 24));
        const int y = std::clamp(inputBounds_->y + inputBounds_->height, 0, std::max(0, frame.h - 24)) + frame.y;
        const SDL_Rect preview{x, y, frame.w - x, 24};
        SDL_SetRenderDrawColor(ren_, 34, 41, 54, 255);
        SDL_RenderFillRect(ren_, &preview);
        drawHostText(ren_, composition_, x + 5, y + 17, frame.w - 4, {240, 244, 250, 255});
    }
#ifndef _WIN32
    float sx, sy;
    SDL_RenderGetScale(ren_, &sx, &sy);
    if (menuScale_ > 1)
        SDL_RenderSetScale(ren_, sx * menuScale_, sy * menuScale_);
    drawMenu();
    if (menuScale_ > 1)
        SDL_RenderSetScale(ren_, sx, sy);
#endif
    SDL_RenderPresent(ren_);
}

void Window::close() {
    storageStats_.close();
    files_.close();
#ifdef _WIN32
    nativeMenuDetach(win_);
#endif
    if (tex_) SDL_DestroyTexture(tex_);
    if (ren_) SDL_DestroyRenderer(ren_);
    if (win_) SDL_DestroyWindow(win_);
    tex_ = nullptr;
    ren_ = nullptr;
    win_ = nullptr;
    SDL_Quit();
}

void Window::post(WindowAction action) { actions_.push_back(std::move(action)); }

WindowAction Window::nextAction() {
    if (actions_.empty())
        return {};
    auto action = std::move(actions_.front());
    actions_.pop_front();
    return action;
}

int Window::backingScale() const {
#ifdef __APPLE__
    int points = 0, pixels = 0;
    SDL_GetWindowSize(win_, &points, nullptr);
    SDL_GetRendererOutputSize(ren_, &pixels, nullptr);
    if (points > 0 && pixels >= points)
        return std::clamp((pixels + points / 2) / points, 1, 3);
#endif
    return 1;
}

bool Window::configurePanel(PanelConfig config, int zoom, bool desktop) {
    const auto width = config.width;
    const auto height = config.height;
    uint32_t format = SDL_PIXELFORMAT_RGB565;
#ifdef TELA_SUPPORT_32BPP
    if (config.format == LV_COLOR_FORMAT_XRGB8888)
        format = SDL_PIXELFORMAT_RGB888;
#endif
    int currentWidth = 0, currentHeight = 0;
    uint32_t currentFormat = SDL_PIXELFORMAT_UNKNOWN;
    if (tex_)
        SDL_QueryTexture(tex_, &currentFormat, nullptr, &currentWidth, &currentHeight);
    const bool textureChanged = currentWidth != width || currentHeight != height || currentFormat != format;
    if (textureChanged) {
        auto* next = SDL_CreateTexture(ren_, format, SDL_TEXTUREACCESS_STREAMING, width, height);
        if (!next) {
            std::fprintf(stderr, "[sim] SDL_CreateTexture failed: %s\n", SDL_GetError());
            return false;
        }
        if (tex_)
            SDL_DestroyTexture(tex_);
        tex_ = next;
    }
    cancelPointer();
    zoom_ = zoom;
    desktop_ = desktop;
    // Enhanced panels are already rendered in backing pixels. Device zoom
    // stays in window points so switching modes keeps the same apparent size.
    menuScale_ = desktop ? backingScale() : 1;
    const int windowHeight = height + toolbarHeight();
    SDL_RenderSetLogicalSize(ren_, width, windowHeight);
    SDL_RenderSetIntegerScale(ren_, SDL_TRUE);
    if (!fullscreen()) {
        const auto points = [&](int px) { return (px * zoom_ + menuScale_ - 1) / menuScale_; };
        SDL_SetWindowSize(win_, points(width), points(windowHeight));
    }
    force_present_ = true;
    return true;
}

int Window::maxScale(PanelConfig size, bool desktop) const {
    SDL_Rect bounds{};
    const bool gotBounds = SDL_GetDisplayUsableBounds(SDL_GetWindowDisplayIndex(win_), &bounds) == 0;
    if (!gotBounds)
        return 100;
    int top = 0, left = 0, bottom = 0, right = 0;
    SDL_GetWindowBordersSize(win_, &top, &left, &bottom, &right);
    const int scale = desktop ? backingScale() : 1;
    const int bar = toolbarHeight() / menuScale_;
    const int horizontal = (bounds.w - left - right) * scale * 100 / size.width;
    const int vertical = desktop ? (bounds.h - top - bottom - bar) * scale * 100 / size.height
                                 : (bounds.h - top - bottom) * 100 / (size.height + bar);
    return std::clamp(std::min(horizontal, vertical), 25, 300);
}

int Window::fitZoom(PanelConfig size) const { return std::max(1, maxScale(size, false) / 100); }

int Window::desktopScale() const {
#ifdef _WIN32
    return nativeWindowScale(win_);
#elif defined(__APPLE__)
    return backingScale() * 100;
#else
    float dpi = 0.0f;
    const bool gotDpi = SDL_GetDisplayDPI(SDL_GetWindowDisplayIndex(win_), nullptr, &dpi, nullptr) == 0;
    if (!gotDpi)
        return 100;
    return std::clamp(static_cast<int>(std::lround(100.0f * dpi / 96.0f)), 100, 300);
#endif
}

bool Window::fullscreen() const { return (SDL_GetWindowFlags(win_) & SDL_WINDOW_FULLSCREEN) != 0; }

bool Window::toggleFullscreen() {
    const bool enter = !fullscreen();
#ifdef _WIN32
    if (enter)
        nativeMenuVisible(win_, false);
#endif
    const auto flags = enter ? static_cast<uint32_t>(SDL_WINDOW_FULLSCREEN_DESKTOP) : 0U;
    const bool ok = SDL_SetWindowFullscreen(win_, flags) == 0;
#ifdef _WIN32
    if (!fullscreen())
        nativeMenuVisible(win_, true);
#endif
    configurePanel(panel_->config(), zoom_, desktop_);
    return ok;
}

void Window::refreshMenu(bool desktop, int scale, int colorBits, bool smoothing, std::optional<bool> embeddedIcons,
                         const std::vector<std::filesystem::path>& recent) {
#ifdef _WIN32
    nativeMenuRefresh(win_, desktop, scale, colorBits, panel_->colorBits(), smoothing, embeddedIcons, fullscreen(), recent);
    if (!fullscreen())
        SDL_SetWindowSize(win_, panel_->width() * zoom_, panel_->height() * zoom_);
#else
    desktop_ = desktop;
    scale_ = scale;
    colorBits_ = colorBits;
    smoothing_ = smoothing;
    embeddedIcons_ = embeddedIcons;
    recent_ = recent;
    force_present_ = true;
#endif
}

std::filesystem::path Window::chooseFile(bool save) const {
#ifdef _WIN32
    return nativeChooseFile(win_, save);
#elif defined(__APPLE__)
    return chooseMacFile(save);
#else
    int channel[2];
    if (pipe(channel) != 0)
        return {};
    const char* args[] = {
        "zenity", "--file-selection", save ? "--title=Сохранить снимок" : "--title=Открыть BAX или HTML",
        save ? "--file-filter=PNG | *.png" : "--file-filter=BAX, HTML | *.bax *.BAX *.html *.HTML *.htm *.HTM",
        save ? "--save" : nullptr, save ? "--confirm-overwrite" : nullptr, nullptr,
    };
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, channel[1], STDOUT_FILENO);
    posix_spawn_file_actions_addclose(&actions, channel[0]);
    posix_spawn_file_actions_addclose(&actions, channel[1]);
    pid_t pid = 0;
    const int started = posix_spawnp(&pid, args[0], &actions, nullptr, const_cast<char* const*>(args), environ);
    posix_spawn_file_actions_destroy(&actions);
    ::close(channel[1]);
    if (started != 0) {
        ::close(channel[0]);
        report("File dialogs require Zenity. Use --open FILE or drop a BAX or HTML file on the window.");
        return {};
    }
    std::string file;
    char chunk[1024];
    for (ssize_t n; (n = read(channel[0], chunk, sizeof(chunk))) > 0;)
        file.append(chunk, n);
    ::close(channel[0]);
    int status = 0;
    const bool dialogFailed = waitpid(pid, &status, 0) < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0 || file.empty();
    if (dialogFailed)
        return {};
    if (file.back() == '\n')
        file.pop_back();
    auto path = hostPath(file);
    if (save && path.extension().empty())
        path += ".png";
    return path;
#endif
}

void Window::browseFiles() {
    if (!files_.open(win_))
        report(std::string("Не удалось открыть просмотр LittleFS: ") + SDL_GetError());
}

void Window::showStorageStats() {
    if (!storageStats_.open(win_))
        report(std::string("Не удалось открыть статистику LittleFS: ") + SDL_GetError());
}

void Window::report(const std::string& message) const {
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "TelaOS", message.c_str(), win_);
}

void Window::about(const std::string& info) const {
    const SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Закрыть"},
        {0, 1, "Копировать"},
    };
    const SDL_MessageBoxData dialog{SDL_MESSAGEBOX_INFORMATION, win_, "О программе", info.c_str(), 2, buttons, nullptr};
    int button = 0;
    if (SDL_ShowMessageBox(&dialog, &button) == 0 && button == 1)
        SDL_SetClipboardText(info.c_str());
}

}  // namespace Sim
