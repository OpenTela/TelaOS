"""Exercise the companion protocol without a BLE radio."""
import asyncio
import importlib.util
import json
import struct
import threading
import tempfile
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import unittest
from pathlib import Path
from unittest.mock import AsyncMock, MagicMock, patch

spec = importlib.util.spec_from_file_location("assistant", Path(__file__).resolve().parents[2] / "tools/ble_assistant.py")
assistant = importlib.util.module_from_spec(spec)
with patch.dict("sys.modules", {"bleak": MagicMock(), "requests": MagicMock()}):
    spec.loader.exec_module(assistant)


class BridgeTests(unittest.IsolatedAsyncioTestCase):
    async def test_push_panel_with_bax_resources(self):
        bridge = assistant.BLEAssistant()
        bridge.send = AsyncMock(return_value=("ok", {}))
        bridge.send_binary = AsyncMock()
        with tempfile.TemporaryDirectory() as work:
            app = Path(work) / "panel"
            res = app / "resources"
            res.mkdir(parents=True)
            (app / "panel.bax").write_bytes(b"<app/>")
            (res / "face.png").write_bytes(b"pixel")
            await bridge._push_app(str(app))
            args = bridge.send.await_args.args
            self.assertEqual(args[:2], ("app", "push"))
            self.assertEqual(args[2][:2], ["panel", "*"])
            sizes = json.loads(args[2][2])
            self.assertEqual(sizes, {"panel.bax": 6, "resources/face.png": 5})
            bridge.send_binary.assert_awaited_once_with(b"<app/>pixel")

    async def test_push_rejects_resource_overflow_before_sending(self):
        bridge = assistant.BLEAssistant()
        bridge.send = AsyncMock()
        with tempfile.TemporaryDirectory() as work:
            app = Path(work) / "panel"
            res = app / "resources"
            res.mkdir(parents=True)
            (app / "panel.bax").write_bytes(b"<app/>")
            long_name = res / ("я" * 17 + ".png")
            long_name.write_bytes(b"pixel")
            await bridge._push_app(str(app))
            long_name.unlink()
            for idx in range(16):
                (res / f"{idx}.png").write_bytes(b"pixel")
            await bridge._push_app(str(app))
            bridge.send.assert_not_awaited()

    async def test_byte_stream(self):
        bridge = assistant.BLEAssistant()
        bridge._handle_fetch = AsyncMock()
        message = {"method": "GET", "url": "https://example.org/путь", "frames": 1, "id": 3}
        data = json.dumps(message, ensure_ascii=False).encode()
        for i, byte in enumerate(data):
            tag = b'F!' if i == len(data) - 1 else b'F+'
            bridge._on_tx_notify(None, tag + struct.pack("<HB", i, byte))
        await asyncio.sleep(0)
        bridge._handle_fetch.assert_awaited_once_with(message)

    def test_fragmentation(self):
        url = "https://example.org/путь"
        png = b"\x89PNG\x00\xff" * 150
        for mtu in (23, 185, 517):
            chunks = list(assistant.BLEAssistant._response_frames(4, 200, url, png, mtu))
            buf = bytearray()
            for i, chunk in enumerate(chunks):
                self.assertLessEqual(len(chunk), min(512, mtu - 3))
                self.assertEqual(chunk[:2], b'R!' if i + 1 == len(chunks) else b'R+')
                self.assertEqual(struct.unpack_from("<II", chunk, 2), (4, len(buf)))
                buf.extend(chunk[10:])
            self.assertEqual(buf, struct.pack("<HH", 200, len(url.encode())) + url.encode() + png)

    def test_web_access(self):
        hits = []

        class Site(BaseHTTPRequestHandler):
            def log_message(self, *args):
                pass

            def do_GET(self):
                hits.append(self.path)
                self.send_response(200)
                if self.path == "/allowed":
                    self.send_header("Access-Control-Allow-Origin", self.headers["Origin"])
                self.end_headers()
                self.wfile.write(b"payload")

        with ThreadingHTTPServer(("127.0.0.1", 0), Site) as site:
            base = f"http://127.0.0.1:{site.server_port}"
            threading.Thread(target=site.serve_forever, daemon=True).start()
            try:
                def fetch(path, public):
                    return assistant.BLEAssistant._web_request(
                        "GET", base + path, None, False, public, "https://example.org")

                with self.assertRaises(OSError):
                    fetch("/blocked", True)
                self.assertEqual(fetch("/allowed", False), (200, b"payload", base + "/allowed"))
                with self.assertRaisesRegex(ValueError, "Cross-origin"):
                    fetch("/denied", False)
                self.assertEqual(hits, ["/allowed", "/denied"])
            finally:
                site.shutdown()

    def test_form_and_document_limit(self):
        hits = []
        form = "q=%D0%9E&lang=ru"

        class Site(BaseHTTPRequestHandler):
            def log_message(self, *args):
                pass

            def do_POST(self):
                hits.append((self.headers.get("Content-Type"), self.rfile.read(int(self.headers["Content-Length"]))))
                self.send_response(303)
                self.send_header("Location", "/article")
                self.end_headers()

            def do_GET(self):
                hits.append(self.path)
                self.send_response(200)
                self.end_headers()
                self.wfile.write(b"x" * (256 * 1024 + 1))

        with ThreadingHTTPServer(("127.0.0.1", 0), Site) as site:
            base = f"http://127.0.0.1:{site.server_port}"
            threading.Thread(target=site.serve_forever, daemon=True).start()
            try:
                fetch = assistant.BLEAssistant._web_request
                status, data, url = fetch("POST", base + "/send", form, True, False, None, "form", 1024 * 1024)
                self.assertEqual((status, len(data), url), (200, 256 * 1024 + 1, base + "/article"))
                self.assertEqual(hits, [("application/x-www-form-urlencoded", form.encode()), "/article"])
                with self.assertRaisesRegex(ValueError, "too large"):
                    fetch("GET", url, None, False, False, None)
            finally:
                site.shutdown()

    async def test_policy_envelope(self):
        bridge = assistant.BLEAssistant()
        bridge._handle_fetch = AsyncMock()
        message = {"webUrl": "https://example.org/", "publicOnly": True, "method": "GET", "id": 5}
        bridge._on_tx_notify(None, json.dumps(message).encode())
        await asyncio.sleep(0)
        bridge._handle_fetch.assert_awaited_once_with(message)

    def test_reject_downgrade(self):
        response = MagicMock(is_redirect=True, headers={"Location": "http://example.org/"})
        with patch.object(assistant.requests, "request") as req:
            req.return_value.__enter__.return_value = response
            with self.assertRaisesRegex(ValueError, "Insecure redirect"):
                assistant.BLEAssistant._request("GET", "https://example.org", None, None, [], True)
            req.assert_called_once()


if __name__ == "__main__":
    unittest.main()
