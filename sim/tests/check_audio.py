"""Audio contract through real BAX, Lua and SDL. Never open a physical speaker."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import wave

SIM = Path(sys.argv[1]).resolve()
ROOT = Path(sys.argv[2]).resolve()
ACID = ROOT / "experiments/acid480"


def run(folder, app, script, audio=True):
    scenario = folder / "test.sim"
    scenario.write_text(script, encoding="utf-8")
    args = [SIM, "--headless", "--open", app, "--script", scenario, "--out", folder]
    if audio:
        args.append("--audio")
    result = subprocess.run(args, timeout=30, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            env={**os.environ, "SDL_AUDIODRIVER": "dummy"})
    if result.returncode:
        raise RuntimeError(result.stdout.decode("utf-8", "replace")[-2400:])


def check_recording(folder, save):
    # No timer and no synth.status(). Transport and capture must keep running.
    app = folder / "record.bax"
    app.write_text("""<app os="1.0" title="Capture" version="1.0">
    <ui default="/test"><page id="test">
      <button x="0" y="0" w="180" h="80" onclick="begin">Begin</button>
      <button x="210" y="0" w="180" h="80" onclick="save">Save</button>
    </page></ui>
    <state><string name="result" default="idle"/></state>
    <script language="lua">
      function begin()
        local grid=string.rep("1101",24)
        local started=synth.update(true,148,1,2,0,0,0,1,grid)
        if started and synth.record(true) then state.result="recording" end
      end
      function save()
        if synth.record(false) then state.result="saved" end
      end
    </script></app>""", encoding="utf-8")
    steps = 'wait 440\ntap 70,40\nwait 1500\nexpect $result "recording"\n'
    if save:
        steps += 'tap 300,40\nwait 160\nexpect $result "saved"\n'
    run(folder, app, steps + "quit\n")
    path, = (folder / "Recordings").glob("*.WAV")
    with wave.open(str(path), "rb") as wav:
        if (wav.getframerate(), wav.getnchannels(), wav.getsampwidth()) != (24000, 1, 2):
            raise AssertionError(wav.getparams())
        frames = wav.getnframes()
        data = wav.readframes(frames)
        if frames < 24000 or len(data) != frames * 2 or not any(data[32768:]):
            raise AssertionError(f"Truncated or silent after the first buffer: {frames}")
        if path.stat().st_size != len(data) + 44:
            raise AssertionError("incorrect WAV length")


def check_stop(folder):
    app = folder / "acid480.bax"
    shutil.copytree(ACID / "resources", folder / "resources")
    script = (ACID / app.name).read_text(encoding="utf-8")
    tag = '<script language="lua">'
    intercept = """
    local nativeUpdate=synth.update
    local started=false
    function synth.update(play,...)
      if not play and started then
        synth.update=nativeUpdate
        state.rejected="yes"
        return false
      end
      started=play
      return nativeUpdate(play,...)
    end
    """
    script = script.replace("</state>", '<string name="rejected" default="no"/></state>')
    app.write_text(script.replace(tag, tag + intercept), encoding="utf-8")
    run(folder, app, """wait 500
tap 53,129
wait 350
expect $playText "STOP"
tap 53,129
wait 600
expect $rejected "yes"
expect $playText "PLAY"
expect $position "0"
quit
""")


def check_surface(folder):
    app = folder / "touch.bax"
    (folder / "resources").mkdir()
    shutil.copy2(ACID / "resources/acid.png", folder / "resources")
    app.write_text("""<app os="1.0" title="Touch" version="1.0">
    <ui default="/test"><page id="test">
      <div x="90" y="90" w="350" h="350"><div x="15" y="15" w="300" h="300">
        <image id="face" src="acid.png" x="20" y="20" w="200" h="100" ontap="point"/>
        <canvas id="pad" x="20" y="130" w="200" h="100" ontap="point"/>
      </div></div>
    </page></ui>
    <state><string name="sx" default="0"/><string name="sy" default="0"/></state>
    <script language="lua">
      function point(x,y) state.sx=tostring(x) state.sy=tostring(y) end
    </script></app>""", encoding="utf-8")
    run(folder, app, """wait 470
tap 150,150
wait 210
expect $sx "25"
expect $sy "25"
tap 175,265
wait 210
expect $sx "50"
expect $sy "30"
quit
""", audio=False)


for case in ("save", "exit", "stop", "surface"):
    with tempfile.TemporaryDirectory() as work:
        folder = Path(work)
        if case in ("save", "exit"):
            check_recording(folder, save=case == "save")
        elif case == "stop":
            check_stop(folder)
        else:
            check_surface(folder)
        print(case, "OK")
