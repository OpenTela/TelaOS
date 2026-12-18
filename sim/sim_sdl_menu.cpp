#include "sim_window.h"

#ifndef _WIN32

#include "sim_host_path.h"
#include "sim_sdl_text.h"

#include <SDL.h>
#include <algorithm>
#include <array>

namespace Sim {
namespace {

constexpr int barHeight = 26;
constexpr int menuWidth = 250;
constexpr int rowHeight = 22;
constexpr int dividerHeight = 6;
constexpr SDL_Color textColor{232, 236, 242, 255};
constexpr SDL_Color headingColor{164, 174, 193, 255};

struct MenuTab {
    const char* label;
    int right;
    int submenu;
};

constexpr std::array tabs{MenuTab{"Файл", 52, 1}, MenuTab{"Вид", 100, 2},
                          MenuTab{"Сервис", 167, 7}, MenuTab{"Справка", 240, 3}};

void fill(SDL_Renderer* renderer, const SDL_Rect& area, uint8_t r, uint8_t g, uint8_t b) {
    SDL_SetRenderDrawColor(renderer, r, g, b, 255);
    SDL_RenderFillRect(renderer, &area);
}

}  // namespace

int Window::toolbarHeight() const { return fullscreen() ? 0 : barHeight * menuScale_; }

int Window::menuRowHeight(const MenuItem& item) {
    return item.kind == MenuItem::Kind::Divider ? dividerHeight : rowHeight;
}

std::vector<Window::MenuItem> Window::menuItems() const {
    using C = WindowCommand;
    using Kind = MenuItem::Kind;
    switch (submenu_) {
        case 1:
            return {{"Открыть BAX", {C::Open}}, {"Недавние ›", {}, 4}, {"Перезагрузить", {C::Reload}},
                    {"На главный экран", {C::Home}}, {"Сохранить снимок", {C::Screenshot}}, {"Выйти", {C::Exit}}};
        case 2: {
            std::vector<MenuItem> rows{
                    {"Режим экрана", {}, 0, false, Kind::Heading},
                    {"Эмуляция устройства", {C::Board}, 0, !desktop_}, {"Расширенный режим", {C::Desktop}, 0, desktop_},
                    {"", {}, 0, false, Kind::Divider},
                    {"Масштаб ›", {}, 5},
                    {"", {}, 0, false, Kind::Divider},
                    {"Расширенные настройки", {}, 0, false, Kind::Heading},
#ifdef TELA_SUPPORT_32BPP
                    {panel_->colorBits() == 32 ? "Глубина цвета (32 бита) ›" : "Глубина цвета (16 бит) ›", {}, 6},
#endif
                    {"Сглаживание текста", {C::Smoothing}, 0, smoothing_}};
            if (embeddedIcons_.has_value())
                rows.push_back({"Embedded-иконки", {C::EmbeddedIcons}, 0, *embeddedIcons_});
            rows.insert(rows.end(), {{"", {}, 0, false, Kind::Divider},
                                    {"Подогнать размер окна", {C::Fit}}, {"Полный экран · F11", {C::Fullscreen}}});
            return rows;
        }
        case 3:
            return {{"О программе", {C::About}}};
        case 4: {
            std::vector<MenuItem> rows{{"‹ Файл", {}, 1}};
            if (recent_.empty())
                rows.push_back({"Список пуст", {}});
            for (size_t i = 0; i < recent_.size(); ++i)
                rows.push_back({pathUtf8(recent_[i].filename()), {C::Recent, static_cast<int>(i)}});
            return rows;
        }
        case 5: {
            std::vector<MenuItem> rows{{"‹ Вид", {}, 2}, {desktop_ ? "Системный" : "Авто", {C::Scale}, 0, scale_ == 0}};
            if (desktop_) {
                for (int scale : {100, 125, 150, 200})
                    rows.push_back({std::to_string(scale) + "%", {C::Scale, scale}, 0, scale_ == scale});
            } else {
                for (int scale : {1, 2, 3})
                    rows.push_back({std::to_string(scale) + "×", {C::Scale, scale}, 0, scale_ == scale});
            }
            return rows;
        }
#ifdef TELA_SUPPORT_32BPP
        case 6:
            return {{"‹ Вид", {}, 2}, {desktop_ ? "Авто (32 бита)" : "Авто (16 бит)", {C::ColorDepth, 0}, 0, colorBits_ == 0},
                    {"16 бит (RGB565)", {C::ColorDepth, 16}, 0, colorBits_ == 16},
                    {"32 бита (XRGB8888)", {C::ColorDepth, 32}, 0, colorBits_ == 32}};
#endif
        case 7:
            return {{"Файлы TelaOS", {C::BrowseFiles}}, {"Статистика", {C::StorageStats}}};
        default:
            return {};
    }
}

bool Window::menuClick(int x, int y) {
    if (!toolbarHeight())
        return false;
    if (y < barHeight) {
        const auto underMouse = std::find_if(tabs.begin(), tabs.end(), [x](const MenuTab& tab) {
            return x >= 0 && x < tab.right;
        });
        const int tab = underMouse != tabs.end() ? underMouse->submenu : 0;
        submenu_ = tab != submenu_ ? tab : 0;
        force_present_ = true;
        return true;
    }
    if (!submenu_)
        return false;
    const auto rows = menuItems();
    const MenuItem* selected = nullptr;
    const int width = std::min(menuWidth, panel_->width() / menuScale_);
    if (x >= 0 && x < width) {
        int bottom = barHeight;
        for (const auto& row : rows) {
            bottom += menuRowHeight(row);
            if (y < bottom) {
                selected = &row;
                break;
            }
        }
    }
    if (selected && selected->kind != MenuItem::Kind::Action)
        return true;
    submenu_ = selected ? selected->submenu : 0;
    if (selected && selected->action.command != WindowCommand::None)
        post(selected->action);
    force_present_ = true;
    return true;
}

void Window::drawMenu() {
    if (!toolbarHeight() || !lv_is_initialized())
        return;
    const int barWidth = (panel_->width() + menuScale_ - 1) / menuScale_;
    fill(ren_, {0, 0, barWidth, barHeight}, 35, 40, 51);
    int left = 0;
    for (const auto& tab : tabs) {
        drawHostText(ren_, tab.label, left + 6, 19, tab.right, textColor);
        left = tab.right;
    }
    const auto rows = menuItems();
    if (rows.empty())
        return;
    const int width = std::min(menuWidth, barWidth);
    int menuHeight = 0;
    for (const auto& row : rows)
        menuHeight += menuRowHeight(row);
    fill(ren_, {0, barHeight, width, menuHeight}, 43, 48, 61);
    int y = barHeight;
    for (const auto& row : rows) {
        if (row.kind == MenuItem::Kind::Divider) {
            fill(ren_, {0, y + dividerHeight / 2, width, 1}, 68, 75, 94);
        } else {
            const bool heading = row.kind == MenuItem::Kind::Heading;
            if (row.selected)
                fill(ren_, {5, y + 7, 5, 5}, 119, 205, 255);
            drawHostText(ren_, row.label, heading ? 8 : 16, y + 16, width - 5, heading ? headingColor : textColor);
        }
        y += menuRowHeight(row);
    }
}

}  // namespace Sim

#endif
