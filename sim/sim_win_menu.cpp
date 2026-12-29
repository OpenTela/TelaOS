#define WINVER 0x0A00
#define _WIN32_WINNT 0x0A00
#define NOMINMAX
#include "sim_win_menu.h"

#include <SDL.h>
#include <SDL_syswm.h>
#include <commctrl.h>
#include <commdlg.h>

#include <array>

namespace Sim {
namespace {

constexpr UINT_PTR recentBase = 100;
constexpr UINT_PTR scaleBase = 200;
#ifdef TELA_SUPPORT_32BPP
constexpr UINT_PTR colorBase = 600;
#endif
constexpr UINT_PTR menuSubclass = 1;
HMENU menu = nullptr;
HWND ownerWindow = nullptr;

HWND hwndFor(SDL_Window* window) {
    SDL_SysWMinfo info{};
    SDL_VERSION(&info.version);
    const bool invalidWindowInfo = !window || !SDL_GetWindowWMInfo(window, &info) || info.subsystem != SDL_SYSWM_WINDOWS;
    if (invalidWindowInfo)
        return nullptr;
    return info.info.win.window;
}

void append(HMENU parent, WindowCommand command, const wchar_t* name, bool checked = false) {
    AppendMenuW(parent, MF_STRING | (checked ? MF_CHECKED : MF_UNCHECKED), static_cast<UINT_PTR>(command), name);
}

void addSubmenu(HMENU parent, HMENU child, const wchar_t* label) {
    AppendMenuW(parent, MF_POPUP, reinterpret_cast<UINT_PTR>(child), label);
}

std::wstring menuLabel(const std::filesystem::path& path) {
    std::wstring name;
    for (wchar_t ch : path.filename().native()) {
        if (ch == L'&')
            name += L'&';
        name += ch;
    }
    return name;
}

LRESULT CALLBACK dispatch(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR data) {
    if (message == WM_COMMAND && HIWORD(wParam) == 0 && lParam == 0) {
        const auto command = LOWORD(wParam);
        auto& window = *reinterpret_cast<Window*>(data);
#ifdef TELA_SUPPORT_32BPP
        if (command >= colorBase) {
            window.post({WindowCommand::ColorDepth, static_cast<int>(command - colorBase)});
        } else
#endif
        if (command >= scaleBase) {
            window.post({WindowCommand::Scale, static_cast<int>(command - scaleBase)});
        } else if (command >= recentBase) {
            window.post({WindowCommand::Recent, static_cast<int>(command - recentBase)});
        } else {
            window.post({static_cast<WindowCommand>(command)});
        }
        return 0;
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

}  // namespace

void nativeMenuAttach(SDL_Window* window, Window& owner) {
    const HWND hwnd = hwndFor(window);
    const bool subclassInstalled = hwnd && SetWindowSubclass(hwnd, dispatch, menuSubclass, reinterpret_cast<DWORD_PTR>(&owner));
    if (subclassInstalled)
        ownerWindow = hwnd;
}

void nativeMenuDetach(SDL_Window* window) {
    if (!ownerWindow || hwndFor(window) != ownerWindow)
        return;
    RemoveWindowSubclass(ownerWindow, dispatch, menuSubclass);
    SetMenu(ownerWindow, nullptr);
    if (menu)
        DestroyMenu(menu);
    menu = nullptr;
    ownerWindow = nullptr;
}

void nativeMenuVisible(SDL_Window* window, bool visible) {
    if (ownerWindow && hwndFor(window) == ownerWindow) {
        SetMenu(ownerWindow, visible ? menu : nullptr);
        DrawMenuBar(ownerWindow);
    }
}

void nativeMenuRefresh(SDL_Window* window, bool desktop, int scale, int colorBits, int effectiveColorBits,
                       bool smoothing, std::optional<bool> embeddedIcons, bool fullscreen,
                       const std::vector<std::filesystem::path>& recent) {
    if (!ownerWindow || hwndFor(window) != ownerWindow)
        return;
    const HMENU next = CreateMenu();
    const HMENU file = CreatePopupMenu();
    append(file, WindowCommand::Open, L"&Открыть\tCtrl+O");
    const HMENU history = CreatePopupMenu();
    if (recent.empty())
        AppendMenuW(history, MF_STRING | MF_GRAYED, 0, L"Список пуст");
    for (size_t i = 0; i < recent.size(); ++i)
        AppendMenuW(history, MF_STRING, recentBase + i, menuLabel(recent[i]).c_str());
    addSubmenu(file, history, L"Недавние");
    append(file, WindowCommand::Reload, L"Перезагрузить приложение\tCtrl+R");
    append(file, WindowCommand::Home, L"На главный экран");
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    append(file, WindowCommand::Screenshot, L"Сохранить снимок экрана");
    append(file, WindowCommand::Exit, L"Выйти");
    addSubmenu(next, file, L"&Файл");

    const HMENU view = CreatePopupMenu();
    AppendMenuW(view, MF_STRING | MF_GRAYED, 0, L"Режим экрана");
    append(view, WindowCommand::Board, L"Эмуляция устройства");
    append(view, WindowCommand::Desktop, L"Расширенный режим");
    CheckMenuRadioItem(view, static_cast<UINT>(WindowCommand::Board), static_cast<UINT>(WindowCommand::Desktop),
                       static_cast<UINT>(desktop ? WindowCommand::Desktop : WindowCommand::Board), MF_BYCOMMAND);
    AppendMenuW(view, MF_SEPARATOR, 0, nullptr);
    const HMENU scales = CreatePopupMenu();
    const auto addScale = [scales](int value, const wchar_t* label) {
        AppendMenuW(scales, MF_STRING, scaleBase + value, label);
    };
    addScale(0, desktop ? L"Системный" : L"Авто");
    if (desktop) {
        addScale(100, L"100%");
        addScale(125, L"125%");
        addScale(150, L"150%");
        addScale(200, L"200%");
    } else {
        addScale(1, L"1×");
        addScale(2, L"2×");
        addScale(3, L"3×");
    }
    CheckMenuRadioItem(scales, scaleBase, scaleBase + 200, scaleBase + scale, MF_BYCOMMAND);
    addSubmenu(view, scales, L"Масштаб");
    AppendMenuW(view, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(view, MF_STRING | MF_GRAYED, 0, L"Расширенные настройки");
#ifdef TELA_SUPPORT_32BPP
    const HMENU colors = CreatePopupMenu();
    AppendMenuW(colors, MF_STRING, colorBase, desktop ? L"Авто (32 бита)" : L"Авто (16 бит)");
    AppendMenuW(colors, MF_STRING, colorBase + 16, L"16 бит (RGB565)");
    AppendMenuW(colors, MF_STRING, colorBase + 32, L"32 бита (XRGB8888)");
    CheckMenuRadioItem(colors, colorBase, colorBase + 32, colorBase + colorBits, MF_BYCOMMAND);
    addSubmenu(view, colors, effectiveColorBits == 32 ? L"Глубина цвета (32 бита)" : L"Глубина цвета (16 бит)");
#else
    (void)colorBits;
    (void)effectiveColorBits;
#endif
    append(view, WindowCommand::Smoothing, L"Сглаживание текста", smoothing);
    if (embeddedIcons.has_value())
        append(view, WindowCommand::EmbeddedIcons, L"Embedded-иконки", *embeddedIcons);
    AppendMenuW(view, MF_SEPARATOR, 0, nullptr);
    append(view, WindowCommand::Fit, L"Подогнать размер окна");
    append(view, WindowCommand::Fullscreen, L"Полноэкранный режим\tF11", fullscreen);
    addSubmenu(next, view, L"&Вид");

    const HMENU tools = CreatePopupMenu();
    append(tools, WindowCommand::BrowseFiles, L"Файлы TelaOS");
    append(tools, WindowCommand::StorageStats, L"Статистика");
    addSubmenu(next, tools, L"&Сервис");

    const HMENU help = CreatePopupMenu();
    append(help, WindowCommand::About, L"О программе");
    addSubmenu(next, help, L"&Справка");
    const HMENU previous = menu;
    menu = next;
    nativeMenuVisible(window, !fullscreen);
    if (previous)
        DestroyMenu(previous);
}

std::filesystem::path nativeChooseFile(SDL_Window* window, bool save) {
    std::array<wchar_t, 32768> path{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = hwndFor(window);
    dialog.lpstrTitle = save ? L"Сохранить PNG" : L"Открыть BAX или HTML";
    dialog.lpstrFilter = save ? L"PNG (*.png)\0*.png\0"
                              : L"BAX, HTML (*.bax;*.html;*.htm)\0*.bax;*.html;*.htm\0"
                                L"HTML (*.html;*.htm)\0*.html;*.htm\0TelaOS BAX (*.bax)\0*.bax\0";
    dialog.lpstrFile = path.data();
    dialog.nMaxFile = static_cast<DWORD>(path.size());
    dialog.lpstrDefExt = save ? L"png" : L"bax";
    dialog.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    if (save && !GetSaveFileNameW(&dialog))
        return {};
    if (!save && !GetOpenFileNameW(&dialog))
        return {};
    return path.data();
}

int nativeWindowScale(SDL_Window* window) {
    const HWND hwnd = hwndFor(window);
    const UINT dpi = hwnd ? GetDpiForWindow(hwnd) : 0;
    return dpi ? static_cast<int>(MulDiv(dpi, 100, USER_DEFAULT_SCREEN_DPI)) : 100;
}

}  // namespace Sim
