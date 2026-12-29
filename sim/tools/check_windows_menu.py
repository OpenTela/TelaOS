#!/usr/bin/env python3
"""Exercise the Windows simulator menu on a separate, non-visible Win32 desktop.

Run from the checkout with the directory containing the simulator's runtime DLLs on PATH.
Pass the path to the executable, for example build/sim/telaos_sim.exe.
"""

import argparse
import configparser
import ctypes as w
from ctypes import wintypes as t
import msvcrt
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import time

from sim_screens import read_png

user = w.WinDLL("user32", use_last_error=True)
kernel = w.WinDLL("kernel32", use_last_error=True)
gdi = w.WinDLL("gdi32", use_last_error=True)
callback = w.WINFUNCTYPE(t.BOOL, t.HWND, t.LPARAM)


def signature(dll, name, args, result):
    func = getattr(dll, name)
    func.argtypes = args
    func.restype = result
    return func


create_desktop = signature(user, "CreateDesktopW", [t.LPCWSTR, t.LPCWSTR, w.c_void_p, t.DWORD, t.DWORD, w.c_void_p], t.HANDLE)
create_file = signature(kernel, "CreateFileW", [t.LPCWSTR, t.DWORD, t.DWORD, w.c_void_p,
                        t.DWORD, t.DWORD, t.HANDLE], t.HANDLE)
get_thread_desktop = signature(user, "GetThreadDesktop", [t.DWORD], t.HANDLE)
set_thread_desktop = signature(user, "SetThreadDesktop", [t.HANDLE], t.BOOL)
current_thread_id = signature(kernel, "GetCurrentThreadId", [], t.DWORD)
enum_windows = signature(user, "EnumDesktopWindows", [t.HANDLE, callback, t.LPARAM], t.BOOL)
enum_children = signature(user, "EnumChildWindows", [t.HWND, callback, t.LPARAM], t.BOOL)
get_menu = signature(user, "GetMenu", [t.HWND], t.HMENU)
get_submenu = signature(user, "GetSubMenu", [t.HMENU, w.c_int], t.HMENU)
item = signature(user, "GetMenuItemID", [t.HMENU, w.c_int], t.UINT)
count = signature(user, "GetMenuItemCount", [t.HMENU], w.c_int)
menu_state = signature(user, "GetMenuState", [t.HMENU, t.UINT, t.UINT], t.UINT)
menu_string = signature(user, "GetMenuStringW", [t.HMENU, t.UINT, t.LPWSTR, w.c_int, t.UINT], w.c_int)
post = signature(user, "PostMessageW", [t.HWND, t.UINT, t.WPARAM, t.LPARAM], t.BOOL)
send = signature(user, "SendMessageW", [t.HWND, t.UINT, t.WPARAM, t.LPCWSTR], t.LPARAM)
class_name = signature(user, "GetClassNameW", [t.HWND, t.LPWSTR, w.c_int], w.c_int)
get_text = signature(user, "GetWindowTextW", [t.HWND, t.LPWSTR, w.c_int], w.c_int)
is_visible = signature(user, "IsWindowVisible", [t.HWND], t.BOOL)
get_id = signature(user, "GetDlgCtrlID", [t.HWND], w.c_int)
get_dlg_item = signature(user, "GetDlgItem", [t.HWND, w.c_int], t.HWND)
client_rect = signature(user, "GetClientRect", [t.HWND, w.POINTER(t.RECT)], t.BOOL)
get_dc = signature(user, "GetDC", [t.HWND], t.HDC)
release_dc = signature(user, "ReleaseDC", [t.HWND, t.HDC], w.c_int)
stock_object = signature(gdi, "GetStockObject", [w.c_int], t.HANDLE)
select_object = signature(gdi, "SelectObject", [t.HDC, t.HANDLE], t.HANDLE)
text_extent = signature(gdi, "GetTextExtentPoint32W", [t.HDC, t.LPCWSTR, w.c_int, w.POINTER(t.SIZE)], t.BOOL)
get_pixel = signature(gdi, "GetPixel", [t.HDC, w.c_int, w.c_int], t.DWORD)
virtual_key = signature(user, "MapVirtualKeyW", [t.UINT, t.UINT], t.UINT)
set_thread_dpi = signature(user, "SetThreadDpiAwarenessContext", [t.HANDLE], t.HANDLE)
window_dpi = signature(user, "GetDpiForWindow", [t.HWND], t.UINT)
signature(user, "CloseDesktop", [t.HANDLE], t.BOOL)
signature(kernel, "WaitForSingleObject", [t.HANDLE, t.DWORD], t.DWORD)
exit_code = signature(kernel, "GetExitCodeProcess", [t.HANDLE, w.POINTER(t.DWORD)], t.BOOL)
signature(kernel, "TerminateProcess", [t.HANDLE, t.UINT], t.BOOL)
signature(kernel, "CloseHandle", [t.HANDLE], t.BOOL)


class Startup(w.Structure):
    _fields_ = [("cb", t.DWORD), ("reserved", t.LPWSTR), ("desktop", t.LPWSTR), ("title", t.LPWSTR),
                *[(n, t.DWORD) for n in ("x", "y", "w", "h", "xchars", "ychars", "fill", "flags")],
                ("show", t.WORD), ("reserved_count", t.WORD), ("reserved_bytes", w.c_void_p),
                ("stdin", t.HANDLE), ("stdout", t.HANDLE), ("stderr", t.HANDLE)]


class Process(w.Structure):
    _fields_ = [("process", t.HANDLE), ("thread", t.HANDLE), ("pid", t.DWORD), ("tid", t.DWORD)]


create_process = signature(kernel, "CreateProcessW", [t.LPCWSTR, t.LPWSTR, w.c_void_p, w.c_void_p, t.BOOL,
                            t.DWORD, w.c_void_p, t.LPCWSTR, w.POINTER(Startup), w.POINTER(Process)], t.BOOL)


def windows(parent=None):
    found = []
    visitor = callback(lambda hwnd, _: found.append(hwnd) or True)
    if parent:
        enum_children(parent, visitor, 0)
    else:
        enum_windows(desktop, visitor, 0)
    return found


def label(hwnd, getter=get_text):
    buf = w.create_unicode_buffer(512)
    getter(hwnd, buf, len(buf))
    return buf.value


def wait(check, description, seconds=6):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        value = check()
        if value:
            return value
        time.sleep(0.06)
    raise AssertionError(description)


def main_window():
    return next((hwnd for hwnd in windows() if label(hwnd) == "TelaOS Sim" and get_menu(hwnd)), None)


def visible_window(title):
    return next((hwnd for hwnd in windows() if label(hwnd) == title and is_visible(hwnd)), None)


def read_settings(path):
    settings = configparser.ConfigParser(interpolation=None)
    settings.read(path, encoding="utf-8")
    return settings


def command(hwnd, group, index, subindex=None):
    menu = get_submenu(get_menu(hwnd), group)
    if subindex is not None:
        menu = get_submenu(menu, index)
        index = subindex
    cid = item(menu, index)
    assert 0 < cid < 65535, (group, index, subindex, cid)
    assert post(hwnd, 0x111, cid, 0)


def menu_caption(menu, index):
    buf = w.create_unicode_buffer(256)
    menu_string(menu, index, buf, len(buf), 0x400)  # MF_BYPOSITION.
    return buf.value


def menu_index(menu, caption):
    return next(i for i in range(count(menu)) if menu_caption(menu, i).startswith(caption))


def view_menu(hwnd):
    return get_submenu(get_menu(hwnd), 1)


def view_command(hwnd, caption, subindex=None):
    command(hwnd, 1, menu_index(view_menu(hwnd), caption), subindex)


def view_checked(hwnd, caption, subindex=None):
    menu = view_menu(hwnd)
    index = menu_index(menu, caption)
    if subindex is not None:
        menu, index = get_submenu(menu, index), subindex
    return bool(menu_state(menu, index, 0x400) & 0x8)


def key(hwnd, vk):
    scan_code = virtual_key(vk, 0) << 16
    assert post(hwnd, 0x100, vk, scan_code | 1)
    assert post(hwnd, 0x101, vk, scan_code | 0xC0000001)


def click(hwnd, x, y, clicks=1):
    point = y << 16 | x
    assert post(hwnd, 0x0200, 0, point)  # WM_MOUSEMOVE.
    for _ in range(clicks):
        assert post(hwnd, 0x0201, 1, point)
        assert post(hwnd, 0x0202, 0, point)


def dialog():
    return next((hwnd for hwnd in windows()
                 if is_visible(hwnd) and label(hwnd) and label(hwnd, class_name) == "#32770"), None)


def choose_file(path):
    expected = "Сохранить PNG" if path.suffix == ".png" else "Открыть BAX или HTML"
    dlg = wait(lambda: next((hwnd for hwnd in windows() if label(hwnd) == expected and is_visible(hwnd)), None),
               "native file dialog")
    edits = [(get_id(hwnd), hwnd) for hwnd in windows(dlg) if label(hwnd, class_name) == "Edit"]
    edit = next((hwnd for cid, hwnd in edits if cid in {0x480, 1001, 1148}), None)
    if edit is None and len(edits) == 1:
        edit = edits[0][1]
    assert edit is not None, edits
    assert send(edit, 0x000C, 0, str(path)), (label(dlg), edits)
    button = get_dlg_item(dlg, 1)
    assert button, (label(dlg), [label(hwnd) for hwnd in windows(dlg)])
    post(dlg, 0x111, 1, button)
    try:
        wait(lambda: not dialog(), "file dialog closed")
    except AssertionError as error:
        remaining = dialog()
        controls = [(get_id(hwnd), label(hwnd, class_name), label(hwnd)) for hwnd in windows(remaining)]
        raise AssertionError((label(remaining), controls)) from error


def screenshot(hwnd, path, size):
    command(hwnd, 0, 5)
    choose_file(path)

    def finished_png():
        data = path.read_bytes() if path.is_file() else b""
        return data if data.endswith(b"IEND\xae\x42\x60\x82") else None

    data = wait(finished_png, f"screenshot at {size}")
    assert struct.unpack(">II", data[16:24]) == size
    return data


def launcher_icons(path):
    width, _, rgb = read_png(path)
    return rgb[300 * width * 3:580 * width * 3]  # 720px launcher app grid, below the clock.


def locate_color(path, rgb_hex):
    width, _, rgb = read_png(path)
    offset = rgb.find(bytes.fromhex(rgb_hex) * 3)
    assert offset >= 0 and offset % 3 == 0, f"{path.name} contains #{rgb_hex}"
    y, x = divmod(offset // 3 + 1, width)
    return x, y


def check_window_color(hwnd, x, y, rgb_hex):
    if options.default_renderer:
        return  # Direct3D output is unavailable from a Win32 window DC on the private desktop.
    expected = int.from_bytes(bytes.fromhex(rgb_hex), "little")
    observed = None

    def window_has_pixel():
        nonlocal observed
        dc = get_dc(hwnd)
        if not dc:
            return False
        try:
            observed = get_pixel(dc, x, y)
        finally:
            release_dc(hwnd, dc)
        return observed == expected

    try:
        wait(window_has_pixel, f"presented window contains #{rgb_hex} at ({x}, {y})")
    except AssertionError as error:
        actual = hex(observed) if observed is not None else "unavailable"
        raise AssertionError(f"{error}, GetPixel returned {actual}") from error


def client_size(hwnd):
    rect = t.RECT()
    client_rect(hwnd, w.byref(rect))
    return rect.right, rect.bottom


def button_text_fits(button):
    caption = label(button)
    dc = get_dc(button)
    assert dc, caption
    font = send(button, 0x0031, 0, None) or stock_object(17)  # WM_GETFONT or DEFAULT_GUI_FONT.
    previous_font = select_object(dc, font)
    try:
        size = t.SIZE()
        assert text_extent(dc, caption, len(caption), w.byref(size)), caption
    finally:
        if previous_font:
            select_object(dc, previous_font)
        release_dc(button, dc)
    width, height = client_size(button)
    return size.cx + 12 <= width and size.cy <= height


def bax(path, label):
    path.write_text('<app os="1.0" title="Smoke" version="1">'
                    '<style>#sample { width: 48px; height: 48px; background: #123456; }</style>'
                    f'<ui default="/main"><page id="main"><label x="10%" y="10%">{label}</label>'
                    '<div id="sample" x="30%" y="30%"></div></page></ui></app>', encoding="utf-8")


def open_log(path):
    # The simulator's Windows monitor may retain its copy of stdout briefly
    # after reporting exit. Allow the temporary directory to unlink the log.
    handle = create_file(str(path), 0x40000000, 0x7, None, 2, 0x80, None)
    if handle == w.c_void_p(-1).value:
        raise w.WinError(w.get_last_error())
    return os.fdopen(msvcrt.open_osfhandle(handle, os.O_BINARY | os.O_WRONLY), "wb")


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("executable", type=Path)
parser.add_argument("--default-renderer", action="store_true", help="use SDL's default Windows renderer")
parser.add_argument("--default-stack", action="store_true", help="run with the normal firmware stack limit")
options = parser.parse_args()
exe = options.executable.resolve()
if not exe.is_file():
    parser.error(f"simulator executable not found: {exe}")
desktop_name = f"TelaOSTest-{os.getpid()}"
set_thread_dpi(-4)  # Per Monitor V2. Compare physical client pixels.
desktop = create_desktop(desktop_name, None, None, 0, 0x1FF, None)
if not desktop:
    raise w.WinError(w.get_last_error())
original_desktop = get_thread_desktop(current_thread_id())
if not set_thread_desktop(desktop):
    raise w.WinError(w.get_last_error())
os.environ["SDL_VIDEODRIVER"] = "windows"
if options.default_renderer:
    os.environ.pop("SDL_RENDER_DRIVER", None)
else:
    os.environ["SDL_RENDER_DRIVER"] = "software"
with tempfile.TemporaryDirectory(prefix="telaos-ui-") as temporary:
    root = Path(temporary)
    log_path = root / "sim.log"
    profile = root / "profile"
    profile.mkdir()
    settings = profile / "desktop.ini"
    settings.write_text("[display]\nmode=desktop\ndesktop_scale=125\n", encoding="utf-8")
    path = root / "Проба 100% #1.bax"
    bax(path, "First version")
    with open_log(log_path) as log:
        log_handle = msvcrt.get_osfhandle(log.fileno())
        os.set_handle_inheritable(log_handle, True)
        startup = Startup(cb=w.sizeof(Startup), desktop=desktop_name, flags=0x100, stdout=log_handle, stderr=log_handle)
        proc = Process()
        arguments = [str(exe), "--profile", str(profile)]
        if not options.default_stack:
            arguments += ["--stack", "0"]
        args = w.create_unicode_buffer(subprocess.list2cmdline(arguments))
        if not create_process(str(exe), args, None, None, True, 0, None, str(exe.parent),
                              w.byref(startup), w.byref(proc)):
            raise w.WinError(w.get_last_error())
        try:
            hwnd = wait(main_window, "main SDL window with menu")
            assert count(get_menu(hwnd)) == 4
            wait(lambda: client_size(hwnd) == (600, 600), "scale restored from desktop.ini")
            view = view_menu(hwnd)
            assert [menu_caption(view, i) for i in (0, 1, 2, 4, 6)] == [
                "Режим экрана", "Эмуляция устройства", "Расширенный режим", "Масштаб", "Расширенные настройки"]
            for heading in (0, 6):
                assert menu_state(view, heading, 0x400) & 0x3, "section headings are inactive"
            for mode in (1, 2):
                assert not get_submenu(view, mode), "screen modes are direct choices"
            assert view_checked(hwnd, "Расширенный режим")
            assert not view_checked(hwnd, "Embedded-иконки")
            service = menu_index(get_menu(hwnd), "&Сервис")
            service_menu = get_submenu(get_menu(hwnd), service)
            command(hwnd, service, menu_index(service_menu, "Файлы TelaOS"))
            viewer = wait(lambda: visible_window("LittleFS /"), "LittleFS opens at the root")
            click(viewer, 65, 86, clicks=2)
            wait(lambda: label(viewer) != "LittleFS /", "opened the apps folder")
            assert label(viewer) == "LittleFS /apps", label(viewer)
            click(viewer, 65, 142, clicks=2)
            wait(lambda: label(viewer) == "LittleFS /apps/calculator", "opened a folder with BAX and PNG")
            click(viewer, 65, 86, clicks=2)
            wait(lambda: label(viewer) == "LittleFS /apps", "the first row is the parent folder")
            click(viewer, 68, 27)  # Refresh.
            click(viewer, 28, 27)  # Up.
            wait(lambda: label(viewer) == "LittleFS /", "the Up button returned to the root")
            command(hwnd, service, menu_index(service_menu, "Статистика"))
            stats = wait(lambda: visible_window("Статистика LittleFS"), "LittleFS statistics")
            assert label(stats, class_name) == label(viewer, class_name), "statistics is a regular simulator window"
            assert is_visible(viewer) and main_window() == hwnd
            post(stats, 0x0010, 0, 0)
            wait(lambda: not is_visible(stats), "statistics closed")
            post(viewer, 0x0010, 0, 0)  # Close the viewer's window.
            wait(lambda: not is_visible(viewer), "closed only the LittleFS window")
            assert main_window() == hwnd
            command(hwnd, 0, 0)
            choose_file(path)
            wait(lambda: read_settings(settings).has_option("recent", "file1"), "recent BAX saved")
            view_command(hwnd, "Эмуляция устройства")
            wait(lambda: read_settings(settings).get("display", "mode", fallback="") == "device", "board mode selected")
            wait(lambda: view_checked(hwnd, "Эмуляция устройства"), "board mode checked")
            assert view_checked(hwnd, "Embedded-иконки")
            wait(lambda: client_size(hwnd) == (480, 480), "device emulation defaults to 1×")
            first = screenshot(hwnd, root / "first.png", (480, 480))
            check_window_color(hwnd, *locate_color(root / "first.png", "103452"), "103452")
            bax(path, "Reloaded text")
            command(hwnd, 0, 2)  # Reload.
            second = screenshot(hwnd, root / "second.png", (480, 480))
            assert first != second, "reload displayed written BAX text"
            command(hwnd, 0, 3)  # Home.
            assert screenshot(hwnd, root / "home.png", (480, 480)) != second, "launcher displayed"
            # A mouse down/up pair in one poll must select the dot, even at 1×.
            grid = slice(210 * 480 * 3, 425 * 480 * 3)
            first_grid = read_png(root / "home.png")[2][grid]
            click(hwnd, 240, 452)
            time.sleep(0.2)
            screenshot(hwnd, root / "page2.png", (480, 480))
            second_grid = read_png(root / "page2.png")[2][grid]
            assert second_grid != first_grid, "second dot changes the launcher page"
            # A format-only change replaces the framebuffer but keeps the live widgets.
            point = 452 << 16 | 222
            assert post(hwnd, 0x0200, 0, point)
            assert post(hwnd, 0x0201, 1, point)  # Hold the first dot.
            time.sleep(0.15)
            view_command(hwnd, "Глубина цвета", 2)
            wait(lambda: view_checked(hwnd, "Глубина цвета", 2), "32-bit while pressed")
            assert post(hwnd, 0x0202, 0, point)
            view_command(hwnd, "Глубина цвета", 0)
            wait(lambda: view_checked(hwnd, "Глубина цвета", 0), "automatic depth restored")
            time.sleep(0.2)
            screenshot(hwnd, root / "cancelled.png", (480, 480))
            assert read_png(root / "cancelled.png")[2][grid] == second_grid, "changing depth cancels the press"
            click(hwnd, 222, 452)
            time.sleep(0.2)
            screenshot(hwnd, root / "page1.png", (480, 480))
            assert read_png(root / "page1.png")[2][grid] == first_grid, "first dot restores the launcher page"
            command(hwnd, 0, 1, 0)  # Recent.
            assert screenshot(hwnd, root / "recent.png", (480, 480)) == second, "recent BAX displayed"
            view_command(hwnd, "Масштаб", 0)  # Auto.
            wait(lambda: read_settings(settings).get("display", "device_zoom", fallback="") == "auto",
                 "auto zoom saved")
            auto_size = client_size(hwnd)
            view_command(hwnd, "Подогнать размер окна")

            def fitted_zoom():
                zoom = read_settings(settings).get("display", "device_zoom", fallback="")
                if zoom in {"1", "2", "3"} and client_size(hwnd) == (480 * int(zoom), 480 * int(zoom)):
                    return int(zoom)
                return None

            fit = wait(fitted_zoom, "fit selected a concrete integer zoom")
            expected_auto = 480 * min(fit, max(1, window_dpi(hwnd) // 96))
            assert auto_size == (expected_auto, expected_auto), "auto follows the system scale"
            print(f"Device scale at {window_dpi(hwnd)} DPI: auto {expected_auto // 480}×, fit {fit}×")
            view_command(hwnd, "Масштаб", 1)
            view_command(hwnd, "Расширенный режим")
            wait(lambda: read_settings(settings).get("display", "mode", fallback="") == "desktop",
                 "desktop mode selected")
            wait(lambda: view_checked(hwnd, "Расширенный режим"), "enhanced mode checked")
            assert not view_checked(hwnd, "Embedded-иконки")
            view_command(hwnd, "Масштаб", 3)  # 150%.
            wait(lambda: client_size(hwnd) == (720, 720), "desktop output 720x720")
            command(hwnd, 0, 3)  # Home.
            screenshot(hwnd, root / "png-icons.png", (720, 720))
            png_icons = launcher_icons(root / "png-icons.png")
            view_command(hwnd, "Embedded-иконки")
            wait(lambda: view_checked(hwnd, "Embedded-иконки"), "enabled embedded icons")
            screenshot(hwnd, root / "embedded-icons.png", (720, 720))
            assert launcher_icons(root / "embedded-icons.png") != png_icons
            view_command(hwnd, "Embedded-иконки")
            wait(lambda: not view_checked(hwnd, "Embedded-иконки"), "restored PNG icons")
            screenshot(hwnd, root / "restored-icons.png", (720, 720))
            assert launcher_icons(root / "restored-icons.png") == png_icons
            command(hwnd, 0, 1, 0)  # Recent.
            smoothed = screenshot(hwnd, root / "smoothed.png", (720, 720))
            sample = locate_color(root / "smoothed.png", "123456")
            check_window_color(hwnd, *sample, "123456")
            view = view_menu(hwnd)
            assert menu_caption(get_submenu(view, menu_index(view, "Глубина цвета")), 0) == "Авто (32 бита)"
            view_command(hwnd, "Глубина цвета", 1)
            wait(lambda: any(menu_caption(view_menu(hwnd), i) == "Глубина цвета (16 бит)"
                             for i in range(count(view_menu(hwnd)))),
                 "menu shows the selected 16-bit mode")
            check_window_color(hwnd, *sample, "103452")
            screenshot(hwnd, root / "rgb565.png", (720, 720))
            assert locate_color(root / "rgb565.png", "103452") == sample
            view_command(hwnd, "Глубина цвета", 2)
            wait(lambda: any(menu_caption(view_menu(hwnd), i) == "Глубина цвета (32 бита)"
                             for i in range(count(view_menu(hwnd)))),
                 "menu shows the selected 32-bit mode")
            check_window_color(hwnd, *sample, "123456")
            assert screenshot(hwnd, root / "rgb888.png", (720, 720)) == smoothed
            view_command(hwnd, "Сглаживание текста")
            unsmoothed = screenshot(hwnd, root / "unsmoothed.png", (720, 720))
            assert smoothed != unsmoothed, "the rendered glyphs changed with smoothing off"
            view_command(hwnd, "Полноэкранный режим")
            wait(lambda: not get_menu(hwnd) and client_size(hwnd) != (720, 720), "fullscreen hides native menu")
            key(hwnd, 0x7A)
            wait(lambda: get_menu(hwnd), "F11 restores menu")
            command(hwnd, 3, 0)  # About.
            about = wait(dialog, "About dialog")
            copy = next((child for child in windows(about)
                         if label(child, class_name) == "Button" and label(child) == "Копировать"), None)
            assert copy and button_text_fits(copy), "Copy caption fits the actual dialog button"
            post(about, 0x0010, 0, 0)
            wait(lambda: not dialog(), "About closed")
            prefs = read_settings(settings)
            assert dict(prefs["display"]) == {
                "mode": "desktop", "device_zoom": "1", "desktop_scale": "150",
                "font_smoothing": "false", "color_depth": "32",
            }, settings.read_text(encoding="utf-8")
            command(hwnd, 0, 6)  # Exit.
            assert kernel.WaitForSingleObject(proc.process, 5000) == 0
            kernel.CloseHandle(proc.thread)
            kernel.CloseHandle(proc.process)
            proc = Process()
            args = w.create_unicode_buffer(subprocess.list2cmdline(arguments))
            if not create_process(str(exe), args, None, None, True, 0, None, str(exe.parent),
                                  w.byref(startup), w.byref(proc)):
                raise w.WinError(w.get_last_error())
            hwnd = wait(main_window, "main SDL window after restart")
            wait(lambda: client_size(hwnd) == (720, 720), "restored desktop scale")
            view = view_menu(hwnd)
            assert not view_checked(hwnd, "Сглаживание текста"), "restored smoothing off"
            assert menu_state(get_submenu(view, menu_index(view, "Масштаб")), 3, 0x400) & 0x8, "restored scale selection"
            assert menu_state(get_submenu(view, menu_index(view, "Глубина цвета")), 2, 0x400) & 0x8, "restored 32-bit selection"
            command(hwnd, 0, 1, 0)  # Recent loaded from the previous process.
            assert screenshot(hwnd, root / "restored.png", (720, 720)) == unsmoothed
            command(hwnd, 0, 6)  # Exit.
            assert kernel.WaitForSingleObject(proc.process, 5000) == 0
            print("Windows menu passed: LittleFS, BAX, PNG, view, icons, color depth, smoothing, fullscreen, about, restart")
        except Exception:
            code = t.DWORD()
            exit_code(proc.process, w.byref(code))
            hwnd_now = main_window()
            if hwnd_now:
                print(f"Client area: {client_size(hwnd_now)}", file=sys.stderr)
            print(f"Visible windows: {[label(hwnd) for hwnd in windows() if is_visible(hwnd)]}", file=sys.stderr)
            print(f"Simulator process status: 0x{code.value:08x}", file=sys.stderr)
            if settings.exists():
                print(f"Display settings:\n{settings.read_text(encoding='utf-8')}", file=sys.stderr)
            print(log_path.read_text(encoding="utf-8", errors="replace")[-5200:], file=sys.stderr)
            raise
        finally:
            if proc.process:
                if kernel.WaitForSingleObject(proc.process, 0) != 0:
                    hwnd_now = main_window()
                    if hwnd_now:
                        post(hwnd_now, 0x0010, 0, 0)  # WM_CLOSE, let the firmware exit first.
                        kernel.WaitForSingleObject(proc.process, 3000)
                if kernel.WaitForSingleObject(proc.process, 0) != 0:
                    kernel.TerminateProcess(proc.process, 1)
                    kernel.WaitForSingleObject(proc.process, 5000)
                kernel.CloseHandle(proc.thread)
                kernel.CloseHandle(proc.process)
set_thread_desktop(original_desktop)
user.CloseDesktop(desktop)
