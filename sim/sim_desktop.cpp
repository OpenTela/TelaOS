#include "sim_desktop.h"
#if __has_include("ui/ui_system_controls.h")
#include "ui/ui_shade.h"
#endif
#if __has_include("ui/ui_clipboard.h")
#include "ui/ui_clipboard.h"
#endif

#include "sim_heap.h"
#include "sim_host_path.h"
#include "sim_preview.h"
#include "sim_stack.h"
#include "sim_tela.h"

#include "core/app_manager.h"
#include "hal/display_hal.h"
#ifdef TELA_APP_RELAYOUT
#include "engines/lua/lua_dom.h"
#include "LittleFS.h"
#endif

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdio>
#include <fstream>
#include <limits>
#include <string_view>
#include <utility>

namespace Sim {
namespace {

constexpr size_t maxRecent = 8;
constexpr std::array recentEscapes{
    std::pair{'%', std::string_view{"%25"}},
    std::pair{'\r', std::string_view{"%0D"}},
    std::pair{'\n', std::string_view{"%0A"}},
};

std::string_view trimIni(std::string_view text) {
    constexpr std::string_view whitespace = " \t\r";
    const auto start = text.find_first_not_of(whitespace);
    if (start == std::string_view::npos)
        return {};
    return text.substr(start, text.find_last_not_of(whitespace) - start + 1);
}

int iniNumber(std::string_view value, std::string_view automatic = {}) {
    if (!automatic.empty() && value == automatic)
        return 0;
    if (value.empty())
        return -1;
    int number = 0;
    const auto end = value.data() + value.size();
    const auto result = std::from_chars(value.data(), end, number);
    return result.ec == std::errc{} && result.ptr == end ? number : -1;
}

std::string encodeRecentPath(std::string_view path) {
    std::string encoded;
    for (const char ch : path) {
        const auto escape = std::find_if(recentEscapes.begin(), recentEscapes.end(), [ch](const auto& entry) {
            return entry.first == ch;
        });
        if (escape == recentEscapes.end())
            encoded += ch;
        else
            encoded += escape->second;
    }
    return encoded;
}

std::string decodeRecentPath(std::string_view value) {
    std::string path;
    while (!value.empty()) {
        const auto escape = std::find_if(recentEscapes.begin(), recentEscapes.end(), [value](const auto& entry) {
            return value.starts_with(entry.second);
        });
        if (escape == recentEscapes.end()) {
            path += value.front();
            value.remove_prefix(1);
        } else {
            path += escape->first;
            value.remove_prefix(escape->second.size());
        }
    }
    return path;
}

void home() {
    auto& app = App::Manager::instance();
    app.returnToLauncher();
    app.processPendingLaunch();
}

}  // namespace

Desktop::Desktop(Window& window, Panel& panel, PanelConfig board)
    : window_(window), panel_(panel), board_(board) {}

void Desktop::start(const std::filesystem::path& profile, int requestedZoom, bool boardRequested, bool smoothing,
                    int requestedPercent, int requestedColorBits, bool allowEmbeddedIcons) {
    allowEmbeddedIcons_ = allowEmbeddedIcons;
    if (!profile.empty()) {
        settings_ = profile / "desktop.ini";
        load();
    }
    if (boardRequested) {
        desktop_ = false;
        zoom_ = std::max(1, requestedZoom);
    }
    if (requestedPercent) {
        desktop_ = true;
        percent_ = requestedPercent;
    }
    if (!smoothing)
        smoothing_ = false;
    if (requestedColorBits)
        colorBits_ = requestedColorBits;
    if (!applyDisplay(false)) {
        desktop_ = false;
        zoom_ = 1;
        colorBits_ = 0;
        applyDisplay(false);
    }
    refresh();
}

void Desktop::load() {
    std::ifstream in(settings_, std::ios::binary);
    enum class Section { None, Display, Recent };
    auto section = Section::None;
    std::array<std::filesystem::path, maxRecent> recent;
    const int maxZoom = std::numeric_limits<int>::max() / std::max(board_.width, board_.height);
    for (std::string line; std::getline(in, line);) {
        std::string_view row(line);
        if (row.starts_with("\xEF\xBB\xBF"))
            row.remove_prefix(3);
        if (!row.empty() && row.back() == '\r')
            row.remove_suffix(1);
        const auto token = trimIni(row);
        const bool commentOrEmpty = token.empty() || token.starts_with(';') || token.starts_with('#');
        if (commentOrEmpty)
            continue;
        if (token.starts_with('[') && token.ends_with(']')) {
            section = token == "[display]" ? Section::Display : token == "[recent]" ? Section::Recent : Section::None;
            continue;
        }
        const auto separator = row.find('=');
        if (separator == std::string_view::npos)
            continue;
        const auto key = trimIni(row.substr(0, separator));
        const auto rawValue = row.substr(separator + 1);
        if (section == Section::Recent && key.starts_with("file")) {
            const int index = iniNumber(key.substr(4));
            const bool validIndex = index > 0 && static_cast<size_t>(index) <= recent.size();
            const bool validRecentPath = validIndex && !rawValue.empty() && rawValue.find('\0') == std::string_view::npos;
            if (validRecentPath)
                recent[index - 1] = hostPath(decodeRecentPath(rawValue));
            continue;
        }
        if (section != Section::Display)
            continue;
        const auto value = trimIni(rawValue);
        if (key == "mode") {
            if (value == "desktop" || value == "device")
                desktop_ = value == "desktop";
        } else if (key == "device_zoom") {
            const int zoom = iniNumber(value, "auto");
            if (zoom >= 0 && zoom <= maxZoom)
                zoom_ = zoom;
        } else if (key == "desktop_scale") {
            const int percent = iniNumber(value, "system");
            if (percent == 0 || (percent >= 100 && percent <= 300))
                percent_ = percent;
        } else if (key == "font_smoothing") {
            if (value == "true" || value == "false")
                smoothing_ = value == "true";
        } else if (key == "color_depth") {
            const int bits = iniNumber(value, "auto");
            if (bits == 0 || bits == 16 || bits == 32)
                colorBits_ = bits;
        }
    }
    for (auto& path : recent) {
        if (!path.empty())
            recent_.push_back(std::move(path));
    }
}

void Desktop::save() const {
    if (settings_.empty())
        return;
    auto temp = settings_;
    temp += ".tmp";
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    out << "[display]\n"
        << "mode=" << (desktop_ ? "desktop" : "device") << '\n'
        << "device_zoom=" << (zoom_ ? std::to_string(zoom_) : "auto") << '\n'
        << "desktop_scale=" << (percent_ ? std::to_string(percent_) : "system") << '\n'
        << "font_smoothing=" << (smoothing_ ? "true" : "false") << '\n'
        << "color_depth=" << (colorBits_ ? std::to_string(colorBits_) : "auto") << '\n'
        << "\n[recent]\n";
    for (size_t i = 0; i < recent_.size(); ++i)
        out << "file" << i + 1 << '=' << encodeRecentPath(pathUtf8(recent_[i])) << '\n';
    out.close();
    std::error_code ec;
    if (out)
        std::filesystem::rename(temp, settings_, ec);
    if (!out || ec)
        std::fprintf(stderr, "[sim] cannot save display settings: %s\n", pathUtf8(settings_).c_str());
}

void Desktop::refresh() {
    std::optional<bool> embeddedIcons;
#if defined(TELA_LAUNCHER_ICON_SOURCE) && !defined(NO_BUILTIN_ICONS)
    embeddedIcons = UI::Launcher::embeddedIconsEnabled();
#endif
    window_.refreshMenu(desktop_, desktop_ ? percent_ : zoom_, colorBits_, smoothing_, embeddedIcons, recent_);
}

bool Desktop::open(const std::filesystem::path& path) {
    std::string error;
    if (!SimPreview::open(path, error)) {
        window_.report(error);
        return false;
    }
    std::error_code ec;
    const auto canonical = std::filesystem::canonical(path, ec);
    currentFile_ = ec ? path : canonical;
    std::erase(recent_, currentFile_);
    recent_.insert(recent_.begin(), currentFile_);
    if (recent_.size() > maxRecent)
        recent_.resize(maxRecent);
    save();
    refresh();
    return true;
}

void Desktop::returnHome() {
    SimStack::run([] {
        SimHeap::Firmware firmware;
        home();
    });
}

bool Desktop::applyDisplay(bool running, WindowCommand change) {
    const bool colorOnly = change == WindowCommand::ColorDepth;
    const bool fit = change == WindowCommand::Fit;
    int zoom = 1;
    int density = 0;
    PanelConfig next = board_;
    if (colorOnly) {
        next = panel_.config();
        zoom = appliedZoom_;
        density = appliedDensity_;
    } else {
#ifdef TELA_DISPLAY_CONFIGURE_RESOLUTION
        if (desktop_) {
            density = percent_ ? percent_ : window_.desktopScale();
            if (!percent_ || fit)
                density = std::min(density, window_.maxScale(board_));
            next = {board_.width * density / 100, board_.height * density / 100};
        } else
#endif
        {
            if (fit)
                zoom_ = window_.fitZoom(board_);
            if (zoom_) {
                zoom = zoom_;
            } else {
                const int systemZoom = std::max(1, window_.desktopScale() / (100 * window_.backingScale()));
                zoom = std::min(systemZoom, window_.fitZoom(board_));
            }
        }
    }
    next.format = panelFormat(colorBits_, desktop_);

    const auto previous = panel_.config();
    const bool sizeChanged = next.width != panel_.width() || next.height != panel_.height();
    const bool panelChanged = sizeChanged || next.format != previous.format;
    const bool rebuild = sizeChanged || density != appliedDensity_;
#ifdef TELA_APP_RELAYOUT
    std::string markup;
    if (running && rebuild) {
        const auto& manager = App::Manager::instance();
        if (!manager.inLauncher()) {
#if TELA_SUPPORT_JS
            if (manager.hasDocumentScript())
                return false;
#endif
            // The Lua DOM handles belong to this exact tree. Never silently
            // invalidate them or restart the application on a display change.
            if (LuaDom::hasIssuedHandles() || manager.currentApp().empty())
                return false;
            const auto file = LittleFS.files.find(manager.currentApp().c_str());
            if (file == LittleFS.files.end() || file->second.empty())
                return false;
            markup.assign(file->second.begin(), file->second.end());
        }
    }
#endif
    if (!window_.configurePanel(next, zoom, desktop_))
        return false;
#ifdef TELA_DISPLAY_CONFIGURE_RESOLUTION
    const auto configure = [&] {
#ifdef TELA_DISPLAY_CONFIGURE_COLOR
        return display_configure_mode(next.width, next.height, next.format);
#else
        return display_configure_resolution(next.width, next.height);
#endif
    };
    bool configured = true;
    if (!running) {
        configured = configure();
    } else if (panelChanged) {
        SimStack::run([&] {
            SimHeap::Firmware firmware;
            configured = configure();
        });
    }
    if (!configured) {
        window_.configurePanel(previous, appliedZoom_, appliedDensity_ > 0);
        return false;
    }
#endif
    if (panelChanged)
        panel_.init(next);

    SimTela::setDesktopFontScale(density);
    SimTela::setFontSmoothing(smoothing_);
    bool iconSourceChanged = false;
#if defined(TELA_LAUNCHER_ICON_SOURCE) && !defined(NO_BUILTIN_ICONS)
    const bool fitModeChanged = !running || change == WindowCommand::Board || change == WindowCommand::Desktop;
    if (fitModeChanged) {
        const bool useEmbeddedIcons = allowEmbeddedIcons_ && !desktop_;
        iconSourceChanged = UI::Launcher::embeddedIconsEnabled() != useEmbeddedIcons;
        UI::Launcher::setEmbeddedIconsEnabled(useEmbeddedIcons);
    }
#endif
    appliedDensity_ = density;
    appliedZoom_ = zoom;
    if (running) {
        SimStack::run([&] {
            SimHeap::Firmware firmware;
            auto& manager = App::Manager::instance();
            if (rebuild || (iconSourceChanged && manager.inLauncher())) {
#ifdef TELA_APP_RELAYOUT
                if (!markup.empty()) {
                    manager.relayout(markup.c_str());
                } else
#elif defined(TELA_APP_PREVIEW)
                const auto current = manager.currentApp();
                if (!current.empty()) {
                    manager.launchPreview(current);
                } else
#endif
                {
                    home();
                }
            }
#if __has_include("ui/ui_system_controls.h")
            if (rebuild)
                Shade::instance().relayout();
#endif
            lv_obj_invalidate(lv_screen_active());
            if (colorOnly && panelChanged)
                lv_refr_now(nullptr);
        });
    }
    return true;
}

bool Desktop::pumpActions() {
    for (auto action = window_.nextAction(); action.command != WindowCommand::None; action = window_.nextAction()) {
        const auto command = action.command;
        const auto previousDesktop = desktop_;
        const auto previousZoom = zoom_;
        const auto previousPercent = percent_;
        const auto previousColorBits = colorBits_;
        switch (command) {
            case WindowCommand::Open: {
                const auto path = action.path.empty() ? window_.chooseFile(false) : action.path;
                if (!path.empty())
                    open(path);
                continue;
            }
            case WindowCommand::Reload:
                if (!currentFile_.empty())
                    open(currentFile_);
                continue;
            case WindowCommand::Recent: {
                const bool hasRecentPath = action.value >= 0 && static_cast<size_t>(action.value) < recent_.size();
                if (hasRecentPath) {
                    const auto path = recent_[action.value];
                    open(path);
                }
                continue;
            }
            case WindowCommand::Home:
                returnHome();
                continue;
            case WindowCommand::Screenshot: {
                const auto path = window_.chooseFile(true);
                if (path.empty())
                    continue;
                SimStack::run([] {
                    SimHeap::Firmware firmware;
                    lv_refr_now(nullptr);
                });
                if (!panel_.savePng(path))
                    window_.report("Cannot save screenshot: " + pathUtf8(path));
                continue;
            }
            case WindowCommand::BrowseFiles:
                window_.browseFiles();
                continue;
            case WindowCommand::StorageStats:
                window_.showStorageStats();
                continue;
            case WindowCommand::Scroll:
                SimStack::run([&] {
                    SimHeap::Firmware firmware;
                    scroll_.apply(action.scroll);
                    dismissInactiveKeyboards();
                });
                continue;
            case WindowCommand::Context:
#if __has_include("ui/ui_clipboard.h")
                SimStack::run([&] {
                    SimHeap::Firmware firmware;
                    UI::ClipboardMenu::openAt(action.point.x, action.point.y);
                });
#endif
                continue;
            case WindowCommand::Edit:
                SimStack::run([&] {
                    SimHeap::Firmware firmware;
                    applyKeyboardInput(action.edit);
                });
                continue;
            case WindowCommand::Exit:
                return false;
            case WindowCommand::Board:
                desktop_ = false;
                break;
            case WindowCommand::Desktop:
                desktop_ = true;
                break;
            case WindowCommand::Scale: {
                const bool valid = desktop_ ? action.value == 0 || (action.value >= 100 && action.value <= 300)
                                            : action.value >= 0 && action.value <= 3;
                if (!valid)
                    continue;
                (desktop_ ? percent_ : zoom_) = action.value;
                break;
            }
            case WindowCommand::Smoothing:
                smoothing_ = !smoothing_;
                SimTela::setFontSmoothing(smoothing_);
                SimStack::run([] {
                    SimHeap::Firmware firmware;
                    lv_obj_invalidate(lv_screen_active());
                });
                save();
                refresh();
                continue;
            case WindowCommand::EmbeddedIcons:
#if defined(TELA_LAUNCHER_ICON_SOURCE) && !defined(NO_BUILTIN_ICONS)
                UI::Launcher::setEmbeddedIconsEnabled(!UI::Launcher::embeddedIconsEnabled());
                SimStack::run([] {
                    SimHeap::Firmware firmware;
                    if (App::Manager::instance().inLauncher())
                        home();
                });
                refresh();
#endif
                continue;
            case WindowCommand::Fit:
                break;
            case WindowCommand::ColorDepth: {
#ifdef TELA_SUPPORT_32BPP
                const bool unsupportedDepth = action.value != 0 && action.value != 16 && action.value != 32;
                if (unsupportedDepth)
                    continue;
                colorBits_ = action.value;
                break;
#else
                continue;
#endif
            }
            case WindowCommand::Fullscreen:
                if (!window_.toggleFullscreen())
                    window_.report("Cannot change fullscreen mode");
                refresh();
                continue;
            case WindowCommand::About: {
                const auto info = std::string("TelaOS ") + Core::version() + "\nBuild " TELA_BUILD_REVISION "\n"
                    + std::to_string(panel_.width()) + " × " + std::to_string(panel_.height())
                    + (panel_.colorBits() == 32 ? " · 32 бита" : " · 16 бит")
                    + (desktop_ ? "\nРасширенный режим · " + std::to_string(appliedDensity_) + "%" : "\nЭмуляция устройства")
                    + (smoothing_ ? "\nСглаживание текста включено" : "\nСглаживание текста выключено");
                window_.about(info);
                continue;
            }
            case WindowCommand::None:
                continue;
        }
        if (!applyDisplay(true, command)) {
            desktop_ = previousDesktop;
            zoom_ = previousZoom;
            percent_ = previousPercent;
            colorBits_ = previousColorBits;
            window_.report("Не удалось изменить режим экрана. Вернитесь на главный экран и повторите попытку.");
        } else {
            save();
        }
        refresh();
    }
    return true;
}

}  // namespace Sim
