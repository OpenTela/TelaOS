#!/usr/bin/env python3
"""Exercise the Linux simulator menu on a private Xvfb display."""

import argparse
import configparser
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time

from sim_screens import read_png


def xdo(*args, check=True):
    return subprocess.run(["xdotool", *map(str, args)], check=check, timeout=8,
                          capture_output=True, text=True, encoding="utf-8").stdout


def wait_for(check, description, timeout=8):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        result = check()
        if result:
            return result
        time.sleep(0.08)
    raise AssertionError(description)


def window(title):
    ids = xdo("search", "--onlyvisible", "--name", f"^{re.escape(title)}$", check=False).splitlines()
    return ids[0] if ids else None


def read_settings(path):
    settings = configparser.ConfigParser(interpolation=None)
    settings.read(path, encoding="utf-8")
    return settings


def file_dialog(title, path):
    dialog = wait_for(lambda: window(title), f"dialog {title}")
    xdo("windowfocus", dialog)
    xdo("key", "--clearmodifiers", "ctrl+l")
    time.sleep(0.25)
    xdo("key", "--clearmodifiers", "ctrl+a")
    xdo("type", "--clearmodifiers", "--delay", 25, "--", path)
    # GTK can leave an autocompleted slash after the caret while we type.
    xdo("key", "--clearmodifiers", "shift+End", "Delete")
    xdo("key", "--clearmodifiers", "Return")
    wait_for(lambda: not window(title), f"dialog closed after choosing {path.name}")


def write_bax(path, text):
    path.write_text('<app os="1.0" title="Smoke" version="1">'
                    '<style>#sample { width: 48px; height: 48px; background: #123456; }</style>'
                    f'<ui default="/main"><page id="main"><label x="10%" y="10%">{text}</label>'
                    '<div id="sample" x="30%" y="30%"></div></page></ui></app>', encoding="utf-8")


def check_keyboard(exe, root):
    # Send real X11 events. The robot's "type" bypasses SDL's text input session.
    path = root / "keyboard.bax"
    path.write_text('<app os="1.0" title="Keyboard" version="1"><ui default="/main"><page id="main">'
                    '<input id="entry" x="30" y="12" w="280" h="54"/>'
                    '<input id="other" x="30" y="100" w="280" h="54"/>'
                    '</page></ui></app>', encoding="utf-8")
    script = 'wait 300;shot ready;wait 2500;expect @entry "123";expect @other "456";quit'
    log_path = root / "keyboard.log"
    with log_path.open("wb") as log, subprocess.Popen(
            [exe, "--ephemeral", "--open", path, "--out", root, "--run", script],
            cwd=root, stdout=log, stderr=subprocess.STDOUT) as sim:
        try:
            hwnd = wait_for(lambda: window("TelaOS Sim"), "keyboard test window")
            wait_for((root / "ready.png").exists, "input fields rendered")
            # A normal xdotool click inserts a delay long enough to mask a lost first key.
            xdo("windowfocus", hwnd, "mousemove", "--window", hwnd, 90, 59,
                "mousedown", 1, "mouseup", 1, "type", "--delay", 5, "123")
            xdo("key", "--delay", 0, "Tab", "type", "--delay", 5, "456")
            assert sim.wait(timeout=10) == 0, "X11 keyboard test failed"
        except Exception:
            print(log_path.read_text(encoding="utf-8", errors="replace")[-3000:], file=sys.stderr)
            raise
        finally:
            if sim.poll() is None:
                sim.kill()


def exercise(exe, root):
    path = root / "preview.bax"
    profile = root / "profile"
    settings = profile / "desktop.ini"
    write_bax(path, "First version")
    log_path = root / "sim.log"
    env = {**os.environ, "XDG_CONFIG_HOME": str(root / "config"), "XDG_CACHE_HOME": str(root / "cache"),
           "XDG_DATA_HOME": str(root / "data")}
    with log_path.open("wb") as log, subprocess.Popen([exe, "--profile", profile], cwd=root, env=env,
                                                       stdout=log, stderr=subprocess.STDOUT) as sim:
        try:
            hwnd = wait_for(lambda: window("TelaOS Sim"), "main SDL window", timeout=30)
            xdo("windowfocus", hwnd)
            wait_for(lambda: "[Ready]" in log_path.read_text(encoding="utf-8", errors="replace"), "firmware booted")

            def click(x, y):
                xdo("mousemove", "--window", hwnd, x, y, "sleep", 0.06, "click", 1)
                time.sleep(0.25)

            def row(index):
                click(20, 37 + 22 * index)

            def menu(x, index):
                click(x, 12)
                row(index)

            view_heights = (22, 22, 22, 6, 22, 6, 22, 22, 22, 22, 6, 22, 22)

            def view_row(index):
                click(20, 26 + sum(view_heights[:index]) + view_heights[index] // 2)

            def view(index):
                click(85, 12)
                view_row(index)

            def geometry(width, height):
                return f"Geometry: {width}x{height}" in xdo("getwindowgeometry", hwnd)

            def focus_title():
                return xdo("getwindowfocus", "getwindowname", check=False).strip()

            def screenshot(name, width=480, height=480):
                png = root / f"{name}.png"
                menu(15, 4)
                file_dialog("Сохранить снимок", png)

                def finished_png():
                    data = png.read_bytes() if png.is_file() else b""
                    return data if data.endswith(b"IEND\xae\x42\x60\x82") else None

                data = wait_for(finished_png, f"screenshot {name}")
                assert struct.unpack(">II", data[16:24]) == (width, height)
                return data

            def launcher_icons(name):
                screenshot(name, 720, 720)
                width, _, rgb = read_png(root / f"{name}.png")
                return rgb[300 * width * 3:580 * width * 3]  # 720px launcher app grid, below the clock.

            menu(130, 0)  # Service → Files.
            viewer = wait_for(lambda: window("LittleFS /"), "LittleFS opens at the root")
            xdo("windowfocus", viewer, "key", "--clearmodifiers", "Return")
            wait_for(lambda: window("LittleFS /apps"), "opened the apps folder")
            xdo("key", "--clearmodifiers", "Down", "Down", "Return")
            wait_for(lambda: window("LittleFS /apps/calculator"), "opened a folder with BAX and PNG")
            xdo("key", "--clearmodifiers", "Return")
            wait_for(lambda: window("LittleFS /apps"), "the first row is the parent folder")
            xdo("key", "--clearmodifiers", "Escape")
            wait_for(lambda: not window("LittleFS /apps"), "closed only the LittleFS window")
            menu(130, 1)  # Service → Statistics.
            wait_for(lambda: focus_title() == "Статистика LittleFS", "LittleFS statistics has focus")
            xdo("key", "--clearmodifiers", "Escape")
            wait_for(lambda: focus_title() == "TelaOS Sim", "statistics closed")
            xdo("windowfocus", hwnd, "key", "--clearmodifiers", "ctrl+o")
            file_dialog("Открыть BAX или HTML", path)
            wait_for(lambda: read_settings(settings).has_option("recent", "file1"), "BAX recorded in recent files")
            view(0)  # The heading leaves the popup open.
            view_row(1)  # Board mode.
            wait_for(lambda: geometry(480, 506), "device emulation defaults to 1× plus the toolbar")
            first = screenshot("first")
            write_bax(path, "Reloaded text")
            menu(15, 2)
            reloaded = screenshot("reloaded")
            assert reloaded != first, "reload displayed the edited BAX"
            menu(15, 3)  # Home.
            assert screenshot("home") != reloaded, "launcher displayed"
            # The panel begins below the 26-pixel SDL toolbar. Ignore the clock.
            grid = slice(210 * 480 * 3, 425 * 480 * 3)
            first_grid = read_png(root / "home.png")[2][grid]
            click(240, 26 + 452)
            screenshot("page2")
            assert read_png(root / "page2.png")[2][grid] != first_grid, "second dot changes the launcher page"
            xdo("mousemove", "--window", hwnd, 240, 240, "click", 4)
            time.sleep(0.25)
            screenshot("page1")
            assert read_png(root / "page1.png")[2][grid] == first_grid, "mouse wheel restores the launcher page"
            menu(15, 1)
            row(1)  # Recent.
            assert screenshot("recent") == reloaded, "recent BAX displayed"
            view(4)
            row(1)  # Auto.
            wait_for(lambda: read_settings(settings).get("display", "device_zoom", fallback="") == "auto",
                     "auto zoom saved")
            wait_for(lambda: geometry(480, 506), "auto uses 1× at 96 DPI")
            view(11)  # Fit.
            wait_for(lambda: read_settings(settings).get("display", "device_zoom", fallback="") == "1",
                     "the test display fits only 1× with the toolbar")
            view(4)
            row(2)  # 1×.
            view(2)  # Enhanced mode.
            view(4)
            row(4)  # 150%.
            wait_for(lambda: geometry(720, 746), "720×720 panel and 26-pixel toolbar")
            menu(15, 3)  # Home.
            png_icons = launcher_icons("png-icons")
            view(9)  # Embedded icons.
            assert launcher_icons("embedded-icons") != png_icons
            view(9)  # PNG icons.
            assert launcher_icons("restored-icons") == png_icons
            menu(15, 1)
            row(1)  # Recent.
            smoothed = screenshot("smoothed", 720, 720)
            assert bytes.fromhex("123456") * 3 in read_png(root / "smoothed.png")[2], "Auto uses XRGB8888 on desktop"
            view(7)
            row(2)  # Force RGB565.
            screenshot("rgb565", 720, 720)
            assert bytes.fromhex("103452") * 3 in read_png(root / "rgb565.png")[2], "forced 16-bit pixel"
            view(7)
            row(1)  # Auto restores XRGB8888.
            assert screenshot("rgb888", 720, 720) == smoothed
            view(8)
            wait_for(lambda: not read_settings(settings).getboolean("display", "font_smoothing", fallback=True),
                     "disabled smoothing")
            assert screenshot("unsmoothed", 720, 720) != smoothed, "rendered glyphs changed"
            xdo("windowfocus", hwnd, "key", "--clearmodifiers", "F11")
            wait_for(lambda: geometry(1240, 1000), "fullscreen")
            xdo("key", "--clearmodifiers", "F11")
            wait_for(lambda: geometry(720, 746), "window restored after fullscreen")
            menu(200, 0)
            wait_for(lambda: focus_title() == "О программе", "About dialog has focus")
            xdo("key", "--clearmodifiers", "Return")
            wait_for(lambda: focus_title() == "TelaOS Sim", "About closed")
            menu(15, 5)
            assert sim.wait(timeout=8) == 0
        except Exception:
            print(xdo("search", "--onlyvisible", "--name", ".", "getwindowname", "%@", check=False), file=sys.stderr)
            print(log_path.read_text(encoding="utf-8", errors="replace")[-5000:], file=sys.stderr)
            raise
        finally:
            if sim.poll() is None:
                sim.terminate()
                try:
                    sim.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    sim.kill()
                    sim.wait()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("--on-private-display", action="store_true", help=argparse.SUPPRESS)
    args = parser.parse_args()
    exe = args.executable.resolve()
    if not exe.is_file():
        parser.error(f"simulator executable not found: {exe}")
    if not args.on_private_display:
        missing = [tool for tool in ("xvfb-run", "xauth", "xdotool", "dbus-run-session", "openbox", "zenity")
                   if not shutil.which(tool)]
        if missing:
            parser.error(f"missing tools: {', '.join(missing)}")
        with tempfile.TemporaryDirectory(prefix="telaos-ui-runtime-") as runtime:
            # The private X server has no desktop session, IME or screensaver service.
            env = {**os.environ, "GDK_BACKEND": "x11", "GSK_RENDERER": "cairo", "NO_AT_BRIDGE": "1",
                   "XDG_SESSION_TYPE": "x11", "SDL_IM_MODULE": "none", "XMODIFIERS": "@im=none",
                   "SDL_VIDEO_ALLOW_SCREENSAVER": "1",
                   "SDL_VIDEODRIVER": "x11", "SDL_RENDER_DRIVER": "software", "XDG_RUNTIME_DIR": runtime}
            return subprocess.call(["xvfb-run", "-a", "-s", "-screen 0 1240x1000x24 -dpi 96", "dbus-run-session",
                                    sys.executable, Path(__file__).resolve(), exe, "--on-private-display"], env=env)
    with tempfile.TemporaryDirectory(prefix="telaos-ui-") as directory:
        # Openbox grabs and replays clicks, so X11 may deliver a key before the click.
        check_keyboard(exe, Path(directory))
        env = {**os.environ, "XDG_CONFIG_HOME": directory}
        with subprocess.Popen(["openbox"], stdout=subprocess.DEVNULL, env=env) as manager:
            try:
                wait_for(lambda: xdo("get_desktop", check=False).strip().isdigit(), "Openbox ready")
                exercise(exe, Path(directory))
            finally:
                if manager.poll() is None:
                    manager.terminate()
    print("Linux menu passed: keyboard, LittleFS, BAX, PNG, view, icons, color depth, smoothing, fullscreen, about, exit")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
