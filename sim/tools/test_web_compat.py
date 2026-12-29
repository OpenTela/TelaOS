"""WebView reference viewport and goal checks."""
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import Mock

import web_compat as web


class WebCompat(unittest.TestCase):
    def test_geometry(self):
        def block(text, y, h=20):
            return dict(text=text, x=10, y=y, w=160, h=h)

        reference = [block("One two", 10), block("Next", 40), block("Link", 60), block("Link", 80)]
        actual = [block("ONE\ntwo", 27, 24), block("Next", 61), block("Link", 81)]
        for item in actual:
            item.update(type="label", value=item.pop("text"))
        actual.append(dict(actual[0], visible=False))
        geometry = web.compare_geometry(reference, dict(screen=dict(type="obj", children=actual)))
        self.assertEqual(geometry["matched"], 2)
        first, second = geometry["blocks"]
        self.assertEqual(first["delta"], dict(x=0, y=17, w=0, h=4))
        self.assertEqual(second["gap_delta"], 0)

    def test_viewport(self):
        for size in ([500, 480, 1, "dark"], [480, 326, 1, "dark"],
                     [480, 480, 2, "dark"], [480, 480, 1, "light"]):
            with self.subTest(viewport=size):
                browser = Mock()
                page = browser.new_page.return_value
                page.url = "http://127.0.0.1/index.html"
                page.evaluate.return_value = size
                with self.assertRaisesRegex(ValueError, "viewport"):
                    web.capture_reference(browser, page.url, Path("chrome.png"))
                page.screenshot.assert_not_called()
                page.context.close.assert_called_once()

    @unittest.skipUnless(os.getenv("TELA_TEST_CHROME"), "set TELA_TEST_CHROME to the Chromium executable")
    def test_css_viewport(self):
        from playwright.sync_api import sync_playwright
        with tempfile.TemporaryDirectory() as tmp, sync_playwright() as pw:
            browser = pw.chromium.launch(executable_path=os.environ["TELA_TEST_CHROME"])
            out = Path(tmp)/"test.png"
            page = Path(tmp)/"test.html"
            page.write_text("<!doctype html><style>body{background:red}"
                            "@media(width:480px) and (height:480px) and (prefers-color-scheme:dark)"
                            "{body{background:lime}}</style>", encoding="utf-8")
            web.capture_reference(browser, page.as_uri(), out)
            self.assertEqual(web.read_png(out), (480, 480, bytes([0, 255, 0]) * 480 * 480))
            browser.close()

    def test_goal(self):
        for pixels, blank, expected in [(6912, False, True), (6913, False, False), (0, True, False)]:
            row = dict(diff_pixels=pixels, uniform_chrome=blank)
            web.classify(row, web.DEFAULT_THRESHOLD)
            self.assertEqual(row["within_goal"], expected)
