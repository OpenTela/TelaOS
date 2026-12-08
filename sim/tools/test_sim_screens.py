#!/usr/bin/env python3
"""Tests for sim_screens.py, compare() and report():
python3 -m unittest discover -s sim/tools -p 'test_*.py'"""

import io
import json
import os
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import native_screens  # noqa: E402
import sim_screens  # noqa: E402


def tree(*labels):
    """A screen of stacked labels: (text, id or None) each"""
    kids = []
    for i, (text, name) in enumerate(labels):
        d = {"type": "label", "x": 10, "y": 10 + 30 * i, "w": 100, "h": 20, "value": text}
        if name:
            d["name"] = name
        kids.append(d)
    return {"time_ms": 1000, "screen": {"type": "obj", "x": 0, "y": 0, "w": 480, "h": 480, "children": kids},
            "top": {"type": "obj", "x": 0, "y": 0, "w": 480, "h": 480}}


class Screens(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        root = Path(self.tmp.name)
        self.base, self.head, self.publish = root / "base", root / "head", root / "publish"
        self.base.mkdir()
        self.head.mkdir()

    def tearDown(self):
        self.tmp.cleanup()

    def shot(self, d, name, color, t):
        sim_screens.write_png(d / f"{name}.png", 2, 2, bytes(color) * 4)
        (d / f"{name}.json").write_text(json.dumps(t), "utf-8")

    def entries(self):
        return {e["name"]: e for e in sim_screens.compare(self.base, self.head, self.publish)}

    def test_same_pixels_and_tree(self):
        self.shot(self.base, "app__main", (0, 0, 0), tree(("Hi", "greet")))
        self.shot(self.head, "app__main", (0, 0, 0), tree(("Hi", "greet")))
        self.assertEqual(self.entries()["app__main"]["status"], "same")

    def test_native_parity_checks_pixels_and_trees_except_host_memory(self):
        labels = tree(("Hi", "greet"))
        self.shot(self.base, "launcher", (0, 0, 0), {**labels, "mem": {"stack": 99}})
        self.shot(self.head, "launcher", (0, 0, 0), {**labels, "mem": {"stack": 133}})
        with redirect_stdout(io.StringIO()):
            self.assertTrue(native_screens.compare(self.base, self.head))
        self.shot(self.head, "launcher", (0, 0, 0), tree(("Bye", "greet")))
        with redirect_stdout(io.StringIO()) as output:
            self.assertFalse(native_screens.compare(self.base, self.head))
        self.assertIn("launcher.json differs", output.getvalue())
        self.shot(self.head, "launcher", (255, 0, 0), labels)
        (self.head / "launcher.json").unlink()
        with redirect_stdout(io.StringIO()) as output:
            self.assertFalse(native_screens.compare(self.base, self.head))
        self.assertIn("launcher.png differs", output.getvalue())
        self.assertIn("launcher.json missing on Windows", output.getvalue())

    def test_same_pixels_other_tree_is_changed_unseen(self):
        # what a script addresses changed and no picture shows it: ui.setText("greet") finds nothing
        self.shot(self.base, "app__main", (0, 0, 0), tree(("Hi", "greet")))
        self.shot(self.head, "app__main", (0, 0, 0), tree(("Hi", "hello")))
        e = self.entries()["app__main"]
        self.assertEqual(e["status"], "unseen")
        self.assertEqual(e["changes"], ["Пропала надпись `#greet` «Hi»", "Появилась надпись `#hello` «Hi»"])
        self.assertFalse((self.publish / "after" / "app__main.png").exists())  # nothing to look at

    def test_other_pixels_is_changed(self):
        self.shot(self.base, "app__main", (0, 0, 0), tree(("Hi", "greet")))
        self.shot(self.head, "app__main", (255, 255, 255), tree(("Hi", "greet")))
        e = self.entries()["app__main"]
        self.assertEqual(e["status"], "changed")
        self.assertEqual(e["changes"], [sim_screens.SAME_TREE])

    def test_no_tree_is_same(self):
        sim_screens.write_png(self.base / "app__main.png", 2, 2, bytes(12))
        sim_screens.write_png(self.head / "app__main.png", 2, 2, bytes(12))
        self.assertEqual(self.entries()["app__main"]["status"], "same")

    def report(self):
        entries = sim_screens.compare(self.base, self.head, self.publish)
        return sim_screens.report(entries, [], {"base": "a", "head": "b"}, "")

    def test_report_of_an_unseen_change(self):
        self.shot(self.base, "app__main", (0, 0, 0), tree(("Hi", "greet")))
        self.shot(self.head, "app__main", (0, 0, 0), tree(("Hi", "hello")))
        self.shot(self.base, "app__other", (0, 0, 0), tree(("Bye", None)))
        self.shot(self.head, "app__other", (0, 0, 0), tree(("Bye", None)))
        text = self.report()
        self.assertIn("**изменилось: 0**, незаметно: 1, новых: 0, пропало: 0, без изменений: 1.", text)
        self.assertIn("**Изменилось незаметно** — пиксели те же, а дерево виджетов другое", text)
        self.assertIn("- **app** · main\n    - Пропала надпись `#greet` «Hi»", text)
        self.assertIn("✅ На вид ни один экран не изменился.", text)
        self.assertIn("<summary>Без изменений: 1</summary>", text)

    def test_report_of_nothing_changed_stays_as_it_was(self):
        self.shot(self.base, "app__main", (0, 0, 0), tree(("Hi", "greet")))
        self.shot(self.head, "app__main", (0, 0, 0), tree(("Hi", "greet")))
        text = self.report()
        self.assertIn("**изменилось: 0**, новых: 0, пропало: 0, без изменений: 1.", text)
        self.assertIn("✅ Ни один экран не изменился.", text)
        self.assertNotIn("незаметно", text)


class Styled(unittest.TestCase):
    def test_the_judged_app_once_more_with_the_watch_style(self):
        with tempfile.TemporaryDirectory() as d:
            fixtures = Path(d) / "fixtures"
            app = fixtures / "apps" / sim_screens.JUDGED
            (app / "resources").mkdir(parents=True)
            (app / "resources" / "own.css").write_text("p { color: red; }")
            (app / f"{sim_screens.JUDGED}.bax").write_text(
                '<app title="t">\n  <!-- <app> in a comment -->\n  <link rel="stylesheet" href="own.css">\n'
                '  <ui default="/main"><page id="main"><p>x</p></page></ui>\n</app>\n')
            copy = sim_screens.styled_fixtures(fixtures, Path(d) / "out")
            styled = copy / "apps" / sim_screens.STYLED
            text = (styled / f"{sim_screens.STYLED}.bax").read_text()
            self.assertNotIn(b"\r\n", (styled / f"{sim_screens.STYLED}.bax").read_bytes())
            self.assertTrue(text.startswith('<app title="t">\n  <link rel="stylesheet" href="/system/tela.css">\n'))
            self.assertEqual(text.count("/system/tela.css"), 1)
            self.assertLess(text.index("/system/tela.css"), text.index("own.css"))  # the app's own CSS wins
            self.assertTrue((styled / "resources" / "own.css").is_file())
            self.assertEqual((copy / "apps" / sim_screens.JUDGED / f"{sim_screens.JUDGED}.bax").read_text(),
                             (app / f"{sim_screens.JUDGED}.bax").read_text())  # the judged app as it is
            self.assertFalse((app.parent / sim_screens.STYLED).exists())  # sim/tests/fixtures untouched


class Roomy(unittest.TestCase):
    def test_the_base_runs_on_a_stack_of_a_megabyte(self):
        with tempfile.TemporaryDirectory() as d:
            sim = Path(d) / "fake simulator.py"
            sim.write_text("import json, sys\nprint(json.dumps(sys.argv[1:]))\n", encoding="utf-8")
            _, *options = sim_screens.roomy(sim)
            rc, out = sim_screens.run_sim([sys.executable, str(sim), *options], "output folder")
            self.assertEqual(rc, 0, out)
            self.assertEqual(json.loads(out), ["--stack", str(1 << 20), "--headless", "--out", "output folder"])


class Build(unittest.TestCase):
    def test_build_finds_the_native_executable(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            executable = root / ("telaos_sim.exe" if os.name == "nt" else "telaos_sim")
            executable.touch()
            with patch.object(sim_screens.subprocess, "run") as run:
                run.return_value.returncode = 0
                self.assertEqual(sim_screens.build(root, root, root, root / "build.log"), executable)


if __name__ == "__main__":
    unittest.main()
