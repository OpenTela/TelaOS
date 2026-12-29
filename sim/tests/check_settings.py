"""Settings on the running app and launcher geometry on small panels."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def run(root, name, size, steps, *flags, profile=False, window=False):
    script = root / (name + ".sim")
    script.write_text("wait 500\n" + steps + "\nquit\n", encoding="utf-8")
    out = root / name
    cmd = [sys.argv[1], "--screen", f"{size}x{size}", "--script", str(script), "--out", str(out), *flags]
    cmd += ["--profile", str(root / "profile")] if profile else ["--ephemeral"]
    if not window:
        cmd.append("--headless")
    env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_RENDER_DRIVER="software")
    result = subprocess.run(cmd, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=22)
    if result.returncode:
        raise RuntimeError(f"{name} ({result.returncode})\n" + result.stdout.decode("utf-8", "replace"))
    return out


def grid(root, size, scale=0):
    flags = ["--desktop-scale", str(scale)] if scale else []
    width = size * (scale or 100) // 100
    # The first touch can land outside the cards in the screen margin.
    swipe = f"drag {width - 20},{width//2} 15,{width//2} 300\nwait 350\n"
    out = run(root, f"grid-{size}-{scale}", size,
              "tree first\n" + swipe + "tree second\n" + swipe + "tree third", *flags)
    for index, name in enumerate(("first", "second", "third")):
        tree = json.loads((out / (name + ".json")).read_text(encoding="utf-8"))
        page = tree["screen"]["children"][index]
        if not page.get("visible", True):
            raise AssertionError(f"Swipe missed page {index} on {width}px")
        titles = []
        for cell in page["children"]:
            if cell["type"] != "obj":
                continue
            icon, label = cell["children"]
            titles.append(label["value"])
            overlap = icon["y"] + icon["h"] >= label["y"]
            overflow = label["y"] + label["h"] > cell["y"] + cell["h"]
            if overlap or overflow:
                raise AssertionError(f"{size}px at {scale}%: {cell}")
        if index == 0 and "Calculator" not in titles:
            raise AssertionError(f"Unexpected title truncation: {titles}")


def check_clock(root):
    run(root, "manual", 240, """
expect "10:09" :visible
> sys sync 2.8 2028-02-29T23:29:00Z +05:45
wait 1100
expect "05:14" :visible
expect "Среда, 1 Мар" :visible
drag 120,8 120,125 300
wait 350
tap 177,22
tap "Дата и время"
expect "UTC+05:45" :visible
tap "Формат"
expect "5:14 AM" :visible
tap "5:14 AM"
tap 58,62
tap "Сохранить"
expect "6:14 AM" :visible
tap "01.03.2028"
tap 42,134
tap "Сохранить"
expect "31.03.2028" :visible
tap "Часовой пояс"
tap 58,62
tap 180,62
tap "Применить"
expect "UTC+07:00" :visible
expect "7:29 AM" :visible
> sys sync 2.8 2028-01-01T00:00:00Z -00:30
wait 1100
expect "7:29 AM" :visible
tap 216,22
wait 1100
expect "Пятница, 31 Мар" :visible
""", profile=True)
    run(root, "restored", 240, """
expect "7:29 AM" :visible
expect "Пятница, 31 Мар" :visible
drag 120,8 120,125 300
wait 350
tap 177,22
tap "Дата и время"
expect "UTC+07:00" :visible
tap "Часовой пояс"
tap "Авто"
tap "Синхронизация"
tap "Формат"
> sys sync 2.8 2028-02-29T00:09:00Z -00:30
wait 1200
expect "23:39" :visible
expect "28.02.2028" :visible
expect "UTC-00:30" :visible
""", profile=True)
    run(root, "midnight", 240, """
> sys sync 2.8 2028-02-29T23:59:58Z +00:00
wait 1150
expect "23:59" :visible
expect "Вторник, 29 Фев" :visible
wait 2050
expect "00:00" :visible
expect "Среда, 1 Мар" :visible
drag 120,8 120,115 300
wait 310
tap 177,22
tap "Дата и время"
tap "Формат"
expect "12:00 AM" :visible
tap 216,22
wait 1200
> sys sync 2.8 2028-03-02T12:00:00Z +00:00
wait 1200
expect "12:00 PM" :visible
expect "Четверг, 2 Мар" :visible
> sys time 1793354970
wait 1200
expect "10:09 AM" :visible
expect "Пятница, 30 Окт" :visible
""")


def check_lua_time(root):
    app = root / "clock.bax"
    app.write_text("""<app title="Time check"><ui default="/main"><page id="main">
<label id="stamp" x="5%" y="10%">{sampleTime}</label></page></ui>
<state><string name="sampleTime" default=""/></state>
<script language="lua">
function sample()
    local value = os.date("%Y-%m-%d %H:%M")
    print("CLOCK_SAMPLE", value)
    state.sampleTime = value
end
sample()
</script></app>""", encoding="utf-8")
    run(root, "lua", 480, """
expect @stamp "2026-10-30 10:09"
drag 240,6 240,95 240
wait 350
tap 388,32
tap "Дата и время"
tap "Часовой пояс"
tap 115,125
tap 360,125
tap "Применить"
expect "UTC+01:15" :visible
tap 441,42
wait 350
> ui call sample
wait 150
expect @stamp "2026-10-30 11:24"
""", "--open", str(app))


def check_overlay(root):
    run(root, "document", 480, """
> app launch word
wait 500
tap @text
key Shortcut+A
type "Проверка"
drag 240,6 240,105 230
wait 300
tap 388,32
tap "Экран"
tap "Затемнение"
expect "Выкл." :visible
tap "Автосон"
tap "15 с"
expect "15 с" :visible
key Escape
tap "Дата и время"
tap 110,140
tap 110,125
expect "11" :visible
mode desktop
wait 350
expect "11" :visible
key Escape
expect "10:09" :visible
type "xyz"
key Escape
tap "Об устройстве"
expect "Свободно ОЗУ" :visible
key Escape
key Escape
key Escape
wait 350
expect "Настройки" :hidden
expect @text "Проверка"
""", window=True)
    run(root, "dimming", 240, """
drag 120,8 120,125 300
wait 350
tap 177,22
tap "Экран"
tap "Затемнение"
tap "Автосон"
tap "15 с"
tap 216,22
wait 13200
expect backlight 255
wait 3100
expect backlight 0
tap 120,140
wait 250
expect backlight 255
""")


def check_calibration(root):
    # The test panel stops being legible below 76%. Each answer is given at full brightness.
    steps = """
drag 240,8 240,240 300
wait 350
tap 388,32
tap "Экран"
tap "Калибровка"
tap "Начать"
expect backlight 128
tap 38,42
wait 2300
expect backlight 255
tap "Калибровка"
tap "Начать"
"""
    for answer in ("Нет", "Нет", "Да", "Да", "Да", "Да"):
        steps += f'wait 2200\nexpect backlight 255\ntap "{answer}"\n'
    steps += """
tap "Сохранить"
expect "76%" :visible
drag 430,433 44,433 400
wait 250
expect backlight 197
"""
    run(root, "calibration", 480, steps)


with tempfile.TemporaryDirectory(prefix="tela-settings-") as tmp:
    root = Path(tmp)
    for size in (240, 280, 320, 400, 480):
        grid(root, size)
    grid(root, 240, 150)
    check_clock(root)
    check_lua_time(root)
    check_overlay(root)
    check_calibration(root)
