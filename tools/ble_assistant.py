#!/usr/bin/env python3
"""
BLE Assistant for TelaOS v1.0

Двусторонний Bluetooth мост между часами и ПК/интернетом.

Функции:
  - Синхронизация времени при подключении (sys sync)
  - HTTP proxy: часы делают fetch() -> Python выполняет запрос -> ответ обратно
  - CLI: отправка команд на часы
  - Бинарный трансфер: скриншоты, push файлов

Протокол v2:
  Запрос:  [id, "subsystem", "command", [args...]]
  Ответ:   [id, "ok"|"error", {data}]

Требования:
  pip install bleak requests lz4 Pillow

Запуск:
  python ble_assistant.py              # Поиск FutureClock
  python ble_assistant.py --scan       # Список BLE устройств
  python ble_assistant.py --addr XX:XX:XX:XX:XX:XX
  python ble_assistant.py --daemon     # Без CLI, только proxy + sync
"""

import asyncio
import json
import struct
import sys
import os
import time
import hashlib
import argparse
import signal
from datetime import datetime, timezone, timedelta

try:
    from bleak import BleakClient, BleakScanner
except ImportError:
    print("ERROR: bleak required. Install: pip install bleak")
    sys.exit(1)

try:
    import requests
except ImportError:
    print("WARNING: requests not installed. HTTP proxy disabled.")
    requests = None

# -- BLE UUIDs --------------------------------------------------
SERVICE_UUID = "12345678-1234-5678-1234-56789abcdef0"
TX_CHAR_UUID = "12345678-1234-5678-1234-56789abcdef1"  # watch -> PC (notify)
RX_CHAR_UUID = "12345678-1234-5678-1234-56789abcdef2"  # PC -> watch (write)
BIN_CHAR_UUID = "12345678-1234-5678-1234-56789abcdef3"  # binary chunks

PROTOCOL_VERSION = "2.10"
DEVICE_NAME = "FutureClock"

# -- Global state -----------------------------------------------
request_id = 0
pending_responses = {}  # id -> asyncio.Future
bin_buffer = bytearray()
bin_expected_size = 0
bin_expected_chunks = {}


def next_id():
    global request_id
    request_id += 1
    return request_id


def log(tag, msg):
    ts = datetime.now().strftime("%H:%M:%S")
    print(f"[{ts}] {tag} {msg}")


def log_rx(msg):
    log("<-", msg)


def log_tx(msg):
    log("->", msg)


# -- Timezone detection -----------------------------------------
def get_local_timezone():
    """Returns timezone offset as string like '+03:00' or '-05:30'"""
    now = datetime.now(timezone.utc)
    local = datetime.now().astimezone()
    offset = local.utcoffset()
    total_seconds = int(offset.total_seconds())
    sign = "+" if total_seconds >= 0 else "-"
    total_seconds = abs(total_seconds)
    hours = total_seconds // 3600
    minutes = (total_seconds % 3600) // 60
    return f"{sign}{hours:02d}:{minutes:02d}"


def get_utc_iso():
    """Returns current UTC time as ISO 8601 string"""
    return datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


# -- Crash log (sys crash) ---------------------------------------
RESETS = {
    "panic": "crash (exception or abort)", "int_wdt": "interrupt watchdog",
    "task_wdt": "task watchdog", "wdt": "watchdog", "brownout": "power dip (brownout)",
    "sw": "reboot", "poweron": "power-on", "ext": "reset pin", "deepsleep": "deep sleep wake-up",
}


def crash_text(line):
    """One line of /system/crashes.log (JSON) as a sentence"""
    try:
        c = json.loads(line)
    except json.JSONDecodeError:
        return line
    if not isinstance(c, dict):
        return line
    reset = c.get("reset", "?")
    text = RESETS.get(reset, f"reset: {reset}")
    if "up" in c:
        text += f" after {c['up']} s"
        text += f" in {c['app']}" if c.get("app") else " in the launcher"
        text += f", firmware {c.get('fw', '?')} ({c.get('part', '?')})"
    if c.get("rollback"):
        text += " - the watch went back to the previous firmware"
    return text


# -- BLE Communication -----------------------------------------
class BLEAssistant:
    def __init__(self, address=None, daemon=False):
        self.address = address
        self.daemon = daemon
        self.client = None
        self._fetch_bytes = bytearray()
        self.connected = False
        self.synced = False

    # -- Discovery ------------------------------------------
    @staticmethod
    async def scan(timeout=5.0):
        """Scan for BLE devices"""
        print(f"Scanning for {timeout}s...")
        devices = await BleakScanner.discover(timeout=timeout, return_adv=True)
        
        found = []
        for d, adv in sorted(devices.values(), key=lambda x: x[1].rssi, reverse=True):
            name = d.name or "?"
            rssi = adv.rssi
            marker = " <- " if DEVICE_NAME in (name or "") else "   "
            print(f"  {d.address}  {rssi:4d} dBm  {marker}{name}")
            if DEVICE_NAME in (name or ""):
                found.append(d.address)
        
        if not found:
            print(f"\n  {DEVICE_NAME} не найден")
        return found

    async def find_device(self, timeout=10.0):
        """Find FutureClock by name"""
        log("*", f"Searching for {DEVICE_NAME}...")
        device = await BleakScanner.find_device_by_name(
            DEVICE_NAME, timeout=timeout
        )
        if device:
            log("*", f"Found: {device.address}")
            return device.address
        return None

    # -- Connection -----------------------------------------
    async def connect(self):
        """Connect and setup notifications"""
        addr = self.address
        if not addr:
            addr = await self.find_device()
            if not addr:
                log("X", f"{DEVICE_NAME} not found")
                return False

        log("*", f"Connecting to {addr}...")
        self.client = BleakClient(
            addr,
            disconnected_callback=self._on_disconnect
        )
        
        try:
            await self.client.connect()
        except Exception as e:
            log("X", f"Connection failed: {e}")
            return False

        self.connected = True
        log("ok", f"Connected to {addr}")

        # Subscribe to TX (JSON responses) and BIN (binary chunks)
        await self.client.start_notify(TX_CHAR_UUID, self._on_tx_notify)
        await self.client.start_notify(BIN_CHAR_UUID, self._on_bin_notify)

        # Auto-sync time
        await self.sync()
        return True

    def _on_disconnect(self, client):
        self.connected = False
        self.synced = False
        log("X", "Disconnected")

    # -- TX notify (JSON responses from watch) --------------
    def _on_tx_notify(self, sender, data: bytearray):
        """Handle JSON messages from watch"""
        if data[:2] in (b"F+", b"F!") and len(data) > 4:
            offset, = struct.unpack_from("<H", data, 2)
            if not offset:
                self._fetch_bytes.clear()
            if offset != len(self._fetch_bytes) or offset + len(data) - 4 > 32768:
                self._fetch_bytes.clear()
                return
            self._fetch_bytes.extend(data[4:])
            if data[:2] == b"F+":
                return
            data, self._fetch_bytes = self._fetch_bytes, bytearray()
        text = data.decode("utf-8", errors="replace")
        
        try:
            msg = json.loads(text)
        except json.JSONDecodeError:
            log_rx(f"(raw) {text[:120]}")
            return

        # Fetch request from watch: {"id": N, "method": "GET", "url": "..."}
        if isinstance(msg, dict) and "method" in msg and ("url" in msg or "webUrl" in msg):
            asyncio.get_event_loop().create_task(self._handle_fetch(msg))
            return

        # Command response: [id, "ok"|"error", {data}]
        if isinstance(msg, list) and len(msg) >= 2:
            rid = msg[0]
            status = msg[1]
            payload = msg[2] if len(msg) > 2 else {}
            
            log_rx(f"[{rid}] {status} {json.dumps(payload, ensure_ascii=False)[:200]}")
            
            if rid in pending_responses:
                pending_responses[rid].set_result((status, payload))
                del pending_responses[rid]
            return

        # Other (text messages etc.)
        log_rx(json.dumps(msg, ensure_ascii=False)[:200])

    # -- BIN notify (binary chunks from watch) --------------
    def _on_bin_notify(self, sender, data: bytearray):
        """Handle binary chunks: [2B chunk_id LE][data]"""
        global bin_buffer
        if len(data) < 2:
            return
        
        chunk_id = struct.unpack("<H", data[:2])[0]
        chunk_data = data[2:]
        
        if chunk_id == 0:
            bin_buffer = bytearray()
        
        bin_buffer.extend(chunk_data)
        
        # Check if complete
        if bin_expected_size > 0 and len(bin_buffer) >= bin_expected_size:
            log("*", f"Binary received: {len(bin_buffer)} bytes ({chunk_id + 1} chunks)")

    # -- Send command ---------------------------------------
    async def send(self, subsystem, cmd, args=None, wait=True, timeout=5.0):
        """Send command, optionally wait for response"""
        rid = next_id()
        msg = [rid, subsystem, cmd]
        if args:
            msg.append(args)

        text = json.dumps(msg, ensure_ascii=False)
        log_tx(f"[{rid}] {subsystem} {cmd} {json.dumps(args or [], ensure_ascii=False)[:120]}")

        if wait:
            future = asyncio.get_event_loop().create_future()
            pending_responses[rid] = future

        await self.client.write_gatt_char(RX_CHAR_UUID, text.encode("utf-8"))

        if wait:
            try:
                status, payload = await asyncio.wait_for(future, timeout)
                return status, payload
            except asyncio.TimeoutError:
                pending_responses.pop(rid, None)
                log("X", f"[{rid}] timeout")
                return "error", {"code": "timeout"}
        
        return "ok", {}

    # -- Sync -----------------------------------------------
    async def sync(self):
        """Send time sync to watch"""
        tz = get_local_timezone()
        utc = get_utc_iso()
        
        log("T", f"Sync: {utc} {tz}")
        status, data = await self.send("sys", "sync", [PROTOCOL_VERSION, utc, tz])
        
        if status == "ok":
            proto = data.get("protocol", "?")
            osv = data.get("os", "?")
            log("T", f"Synced! OS {osv}, protocol {proto}")
            self.synced = True
        else:
            log("X", f"Sync failed: {data}")
        
        return status == "ok"

    # -- HTTP Proxy -----------------------------------------
    async def _handle_fetch(self, msg):
        """Handle HTTP fetch request from watch"""
        rid = msg.get("id", 0)
        method = msg.get("method", "GET")
        url = msg.get("webUrl", msg.get("url", ""))
        body = msg.get("body")
        fmt = msg.get("format")
        fields = msg.get("fields", [])

        log("<>", f"fetch[{rid}] {method} {url[:80]}")

        framed = msg.get("frames") == 1
        limit = 1024 * 1024 if framed and msg.get("document") is True else 256 * 1024
        status, result, final = 0, b"", ""
        try:
            if "webUrl" in msg:
                status, result, final = await asyncio.to_thread(
                    self._web_request, method, url, body, msg.get("redirects", False),
                    msg.get("publicOnly", True), msg.get("origin", ""), fmt, limit)
            else:
                if not requests:
                    raise RuntimeError("requests not installed")
                status, result, final = await asyncio.to_thread(
                    self._request, method, url, body, fmt, fields, msg.get("redirects", True), limit)
        except Exception as error:
            log("X", f"fetch[{rid}] error: {error}")
            result = json.dumps({"error": str(error)}).encode()

        log("<>", f"fetch[{rid}] -> {status} ({len(result)} bytes)")
        if not framed:
            await self._send_fetch_response(rid, status, result.decode("utf-8", "replace"))
            return
        mtu = self.client.mtu_size
        for part in self._response_frames(rid, status, final, result, mtu):
            await self.client.write_gatt_char(RX_CHAR_UUID, part, response=True)

    @staticmethod
    def _web_request(method, url, body, redirects, public_only, origin, fmt=None, limit=256 * 1024):
        """Unprivileged requests never inherit proxy settings, cookies or credentials."""
        import http.client
        import ipaddress
        import socket
        import ssl
        from urllib.parse import urljoin, urlsplit

        if method not in ("GET", "POST"):
            raise ValueError("Invalid method")
        for _ in range(5):
            parsed = urlsplit(url)
            if parsed.scheme not in ("http", "https") or parsed.username is not None:
                raise ValueError("Invalid address")
            if not parsed.hostname or len(url.encode()) > 1024:
                raise ValueError("Invalid host")
            secure = parsed.scheme == "https"
            port = parsed.port or (443 if secure else 80)
            host = parsed.hostname
            # Connect to the checked address itself. TLS still verifies the DNS name.
            sock = None
            for family, kind, proto, _, addr in socket.getaddrinfo(host, port, type=socket.SOCK_STREAM):
                ip = ipaddress.ip_address(addr[0])
                if public_only and (not ip.is_global or ip.is_multicast or ip.is_reserved):
                    continue
                if public_only and ip.version == 6 and (ip.ipv4_mapped or ip.sixtofour or ip.teredo):
                    continue
                candidate = socket.socket(family, kind, proto)
                try:
                    candidate.settimeout(12)
                    candidate.connect(addr)
                except OSError:
                    candidate.close()
                    continue
                sock = candidate
                break
            if sock is None:
                raise OSError("Address unavailable or outside network permission")
            conn = http.client.HTTPConnection(host, port, timeout=12)
            conn.auto_open = False
            try:
                conn.sock = ssl.create_default_context().wrap_socket(sock, server_hostname=host) if secure else sock
                headers = {"Host": parsed.netloc, "User-Agent": "TelaOS-BLEProxy/1.0"}
                if method == "POST" and fmt == "form":
                    headers["Content-Type"] = "application/x-www-form-urlencoded"
                if origin:
                    headers["Origin"] = origin
                path = (parsed.path or "/") + ("?" + parsed.query if parsed.query else "")
                conn.request(method, path, body.encode() if body else None, headers)
                with conn.getresponse() as response:
                    if response.status in (301, 302, 303, 307, 308) and redirects and not origin:
                        url = urljoin(url, response.getheader("Location", ""))
                        if secure and urlsplit(url).scheme != "https":
                            raise ValueError("Insecure redirect")
                        if response.status in (301, 302, 303) and method == "POST":
                            method, body = "GET", None
                        continue
                    if origin and response.getheader("Access-Control-Allow-Origin") not in ("*", origin):
                        raise ValueError("Cross-origin response denied")
                    result = response.read(limit + 1)
                    if len(result) > limit:
                        raise ValueError("Response too large")
                    return response.status, result, url
            finally:
                conn.close()
                sock.close()
        raise ValueError("Too many redirects")

    @staticmethod
    def _request(method, url, body, fmt, fields, redirects, limit=256 * 1024):
        from urllib.parse import urljoin, urlsplit

        for _ in range(5):
            parsed = urlsplit(url)
            if parsed.scheme not in ("http", "https") or parsed.username is not None:
                raise ValueError("Invalid address")
            if len(url.encode()) > 1024:
                raise ValueError("Address too long")
            headers = {"User-Agent": "TelaOS-BLEProxy/1.0"}
            if method == "POST" and fmt == "form":
                headers["Content-Type"] = "application/x-www-form-urlencoded"
            with requests.request(method=method, url=url, data=body.encode() if body else None,
                                  headers=headers, timeout=15,
                                  allow_redirects=False, stream=True) as resp:
                if resp.is_redirect and redirects:
                    url = urljoin(url, resp.headers["Location"])
                    if parsed.scheme == "https" and urlsplit(url).scheme != "https":
                        raise ValueError("Insecure redirect")
                    if resp.status_code in (301, 302, 303) and method == "POST":
                        method, body = "GET", None
                    continue
                result = bytearray()
                for part in resp.iter_content(8192):
                    if len(result) + len(part) > limit:
                        raise ValueError("Response too large")
                    result.extend(part)
                if fields and fmt == "json":
                    try:
                        data = json.loads(result)
                        filtered = {k: data[k] for k in fields if k in data}
                        result = json.dumps(filtered, ensure_ascii=False).encode()
                    except (ValueError, KeyError, TypeError):
                        pass
                return resp.status_code, result, url
        raise ValueError("Too many redirects")

    @staticmethod
    def _response_frames(rid, status, url, body, mtu):
        address = url.encode()
        data = struct.pack("<HH", status, len(address)) + address + body
        width = min(512, max(20, mtu - 3)) - 10
        for offset in range(0, len(data), width):
            tag = b"R!" if offset + width >= len(data) else b"R+"
            yield tag + struct.pack("<II", rid, offset) + data[offset:offset + width]

    async def _send_fetch_response(self, rid, status, body):
        """Legacy firmware accepts one JSON message."""
        msg = json.dumps({"id": rid, "status": status, "body": body}, ensure_ascii=False)
        await self.client.write_gatt_char(RX_CHAR_UUID, msg.encode("utf-8"))

    # -- Binary send (file push) ----------------------------
    async def send_binary(self, data: bytes, chunk_size=250):
        """Send binary data via BIN_CHAR in chunks"""
        total = len(data)
        offset = 0
        chunk_id = 0

        while offset < total:
            end = min(offset + chunk_size, total)
            header = struct.pack("<H", chunk_id)
            packet = header + data[offset:end]
            await self.client.write_gatt_char(BIN_CHAR_UUID, packet)
            offset = end
            chunk_id += 1
            await asyncio.sleep(0.015)  # Match ESP32's 15ms delay

        log("*", f"Binary sent: {total} bytes ({chunk_id} chunks)")

    # -- CLI ------------------------------------------------
    async def cli_loop(self):
        """Interactive command line"""
        print("\n  Команды: sys info | sys screen | app list | app launch <name>")
        print("           app push <dir> | sync | bench [app...] | quit")
        print("           <subsystem> <cmd> [args...]\n")

        while self.connected:
            try:
                line = await asyncio.get_event_loop().run_in_executor(
                    None, lambda: input("assistant> ")
                )
            except (EOFError, KeyboardInterrupt, asyncio.CancelledError):
                break

            line = line.strip()
            if not line:
                continue
            if line in ("quit", "exit", "q"):
                break
            if line == "sync":
                await self.sync()
                continue

            await self._exec_cli(line)

    async def _exec_cli(self, line):
        """Parse and execute CLI command"""
        parts = line.split(None, 2)
        if len(parts) < 1:
            return

        # Special: bench [app ...] -> the watch's memory per app, bench.json
        if parts[0] == "bench":
            await self._bench(line.split()[1:])
            return

        # Single word -> default subsystem is "sys"
        if len(parts) == 1:
            subsystem = "sys"
            cmd = parts[0]
            args = []
        else:
            subsystem = parts[0]
            cmd = parts[1]
            args = []

            # Parse args from third part
            if len(parts) > 2:
                raw = parts[2]
                # Try JSON array first
                if raw.startswith("["):
                    try:
                        args = json.loads(raw)
                    except json.JSONDecodeError:
                        args = [raw]
                else:
                    # Split by spaces, respect quotes
                    args = self._split_args(raw)

        # Special: app push <directory>
        if subsystem == "app" and cmd == "push":
            if args:
                await self._push_app(args[0])
            else:
                print("  Usage: app push <app_directory>")
            return

        # Special: sys ota <firmware.bin> -> flash firmware over BLE
        if subsystem == "sys" and cmd == "ota":
            if args:
                await self._push_ota(args[0])
            else:
                print("  Usage: sys ota <firmware.bin>")
            return

        # Special: sys screen -> save to file
        global bin_expected_size, bin_buffer
        if subsystem == "sys" and cmd == "screen":
            if not args:
                args = ["auto"]
            bin_expected_size = 0
            bin_buffer = bytearray()

        status, data = await self.send(subsystem, cmd, args if args else None)

        # Handle binary payload (screenshot etc)
        if status == "ok" and "bytes" in data:
            bin_expected_size = data["bytes"]
            log("*", f"Expecting {bin_expected_size} bytes binary...")
            # Wait for binary transfer
            for _ in range(100):  # 10s max
                await asyncio.sleep(0.1)
                if len(bin_buffer) >= bin_expected_size:
                    break
            
            if len(bin_buffer) >= bin_expected_size and data.get("type") == "string":
                text = bytes(bin_buffer[:bin_expected_size]).decode("utf-8", "replace")
                if subsystem == "sys" and cmd == "crash":
                    for n, line in enumerate(text.splitlines(), 1):
                        print(f"  {n}. {crash_text(line)}")
                else:
                    print(text)
            elif len(bin_buffer) >= bin_expected_size:
                raw = bin_buffer[:bin_expected_size]
                w = data.get("w", 0)
                h = data.get("h", 0)
                color = data.get("color", "rgb16")
                fmt = data.get("format", "raw")
                raw_size = data.get("raw_size", 0)
                
                png_name = _decode_screenshot(raw, w, h, color, fmt, raw_size)
                if png_name:
                    log("*", f"Saved: {png_name} ({w}x{h}, {color})")
                else:
                    # Fallback: save raw binary
                    os.makedirs("screens", exist_ok=True)
                    fname = os.path.join("screens", f"screen_{int(time.time())}.{fmt}")
                    with open(fname, "wb") as f:
                        f.write(raw)
                    log("*", f"Saved raw: {fname} ({bin_expected_size} bytes)")
            else:
                log("X", f"Binary incomplete: {len(bin_buffer)}/{bin_expected_size}")
        elif status == "ok" and subsystem == "sys" and cmd == "crash":
            print("  Crash log cleared" if args else "  No crashes recorded")

    async def _payload(self, subsystem, cmd, args=None, timeout=10.0):
        """A command whose reply brings a payload: (status, data, its bytes, None if none came)"""
        global bin_expected_size, bin_buffer
        bin_expected_size = 0
        bin_buffer = bytearray()
        status, data = await self.send(subsystem, cmd, args)
        if status != "ok" or "bytes" not in data:
            return status, data, None
        bin_expected_size = data["bytes"]
        for _ in range(int(timeout * 10)):
            if len(bin_buffer) >= bin_expected_size:
                break
            await asyncio.sleep(0.1)
        got = bytes(bin_buffer[:bin_expected_size]) if len(bin_buffer) >= bin_expected_size else None
        bin_expected_size = 0
        return status, data, got

    async def _mem(self):
        """sys mem: {"dram": {...}, "psram": {...}}, the keys of the simulator's "mem"; None if none"""
        status, _, raw = await self._payload("sys", "mem")
        if status != "ok" or raw is None:
            return None
        try:
            return json.loads(raw.decode("utf-8"))
        except (UnicodeDecodeError, json.JSONDecodeError):
            return None

    async def _bench(self, apps, settle=2.5):
        """bench [app ...]: for each app (all, by default) the launcher right before it and its first
        screen, as the simulator measures its screens; bench.json for sim/tools/mem_compare.py"""
        if not apps:
            _, _, raw = await self._payload("app", "list")
            apps = [n for n in (raw or b"").decode("utf-8", "replace").split("\0") if n]
        _, info = await self.send("sys", "info")
        result = {"fw": info.get("fw"), "chip": info.get("chip"), "apps": {}}
        for app in apps:
            await self.send("app", "home")
            await asyncio.sleep(settle)
            before = await self._mem()
            status, _ = await self.send("app", "launch", [app])
            if status != "ok":
                log("X", f"bench: {app} did not start")
                continue
            await asyncio.sleep(settle)
            after = await self._mem()
            result["apps"][app] = {"launcher": before, "app": after}
            if before and after:
                log("*", f"bench {app}: DRAM {(before['dram']['free'] - after['dram']['free']) / 1024:.1f} KB, "
                         f"PSRAM {(before['psram']['free'] - after['psram']['free']) / 1024:.1f} KB, "
                         f"failed {after['dram']['failed'] + after['psram']['failed']}")
        await self.send("app", "home")
        with open("bench.json", "w", encoding="utf-8") as f:
            json.dump(result, f, indent=1, ensure_ascii=False)
        log("*", f"bench.json: {len(result['apps'])} apps. Against the simulator: "
                 "python3 sim/tools/mem_compare.py --watch bench.json --sim <screens>")

    async def _push_ota(self, bin_path):
        """Flash a firmware image (.bin) to the watch over BLE.

        Compresses with LZ4 block format (same codec as the device's screenshot
        path) when python-lz4 is available; otherwise sends raw. SHA-256 is
        always computed over the RAW image - what actually gets written to flash.
        """
        if not os.path.isfile(bin_path):
            print(f"  Not found: {bin_path}")
            return

        raw = open(bin_path, "rb").read()
        if not raw:
            print("  Empty firmware file")
            return

        raw_size = len(raw)
        sha = hashlib.sha256(raw).hexdigest()

        # Try LZ4 block compression (high-compression). store_size=False so the
        # device decodes against the known raw_size, matching LZ4_decompress_safe.
        payload = raw
        comp_size = 0
        try:
            import lz4.block
            packed = lz4.block.compress(raw, mode="high_compression", store_size=False)
            if len(packed) < raw_size:
                payload = packed
                comp_size = len(packed)
        except ImportError:
            print("  (python-lz4 not installed - sending uncompressed; "
                  "pip install lz4 to speed this up)")

        ratio = f", {comp_size * 100 // raw_size}% of raw" if comp_size else ""
        log("->", f"OTA {os.path.basename(bin_path)}: raw={raw_size} "
                 f"comp={comp_size}{ratio}, sha256={sha[:12]}...")

        # Arm device. esp_ota erase happens only after the full image arrives,
        # so the 'ready' ack returns immediately.
        status, resp = await self.send("sys", "ota", [str(raw_size), str(comp_size), sha])
        if status != "ok":
            log("X", f"OTA rejected: {resp}")
            return

        t0 = time.time()
        await self.send_binary(payload)
        dt = time.time() - t0
        log("*", f"Sent {len(payload)} bytes in {dt:.1f}s "
                 f"({len(payload) / dt / 1024:.1f} KB/s) - device verifying & "
                 f"flashing, will reboot on success")
        log("*", "The new firmware is kept after 20 s of running; a reset before that "
                 "brings back the previous one (sys info: ota, sys crash)")

    async def _push_app(self, app_dir):
        """Push app directory to watch"""
        import os
        
        if not os.path.isdir(app_dir):
            # Maybe it's just a .bax file
            if os.path.isfile(app_dir):
                app_name = os.path.splitext(os.path.basename(app_dir))[0]
                with open(app_dir, "rb") as stream:
                    data = stream.read()
                files = [(os.path.basename(app_dir), data)]
            else:
                print(f"  Not found: {app_dir}")
                return
        else:
            app_name = os.path.basename(os.path.normpath(app_dir))
            files = []
            for fname in sorted(os.listdir(app_dir)):
                fpath = os.path.join(app_dir, fname)
                if os.path.isfile(fpath) and not os.path.islink(fpath):
                    with open(fpath, "rb") as stream:
                        files.append((fname, stream.read()))
            # BAX resolves relative image names in resources/. The receiver
            # supports this one subdirectory in the same multi-file transfer.
            resources = os.path.join(app_dir, "resources")
            if os.path.isdir(resources) and not os.path.islink(resources):
                for fname in sorted(os.listdir(resources)):
                    fpath = os.path.join(resources, fname)
                    if os.path.isfile(fpath) and not os.path.islink(fpath):
                        with open(fpath, "rb") as stream:
                            files.append(("resources/" + fname, stream.read()))

        if not files:
            print("  No files to push")
            return
        if len(files) > 16 or any(len(name.encode("utf-8")) >= 48 for name, _ in files):
            print("  app push supports 16 files with paths up to 47 UTF-8 bytes")
            return

        log("->", f"Push {app_name}: {len(files)} files")

        if len(files) == 1:
            # Single file: [name, filename, "size_as_string"]
            fname, fdata = files[0]
            args = [app_name, fname, str(len(fdata))]
            status, data = await self.send("app", "push", args)
        else:
            # Multi-file: [name, "*", "{file:size,...}"]
            files_obj = {name: len(data) for name, data in files}
            files_json = json.dumps(files_obj)
            args = [app_name, "*", files_json]
            status, data = await self.send("app", "push", args)

        if status != "ok":
            log("X", f"Push rejected: {data}")
            return

        # Send binary blob (all files concatenated)
        blob = bytearray()
        for _, fdata in files:
            blob.extend(fdata)

        await self.send_binary(bytes(blob))
        log("ok", f"Push {app_name} complete ({len(blob)} bytes)")

    @staticmethod
    def _split_args(raw):
        """Split arguments respecting quotes"""
        args = []
        current = ""
        in_quote = False
        quote_char = None

        for ch in raw:
            if in_quote:
                if ch == quote_char:
                    in_quote = False
                else:
                    current += ch
            elif ch in ('"', "'"):
                in_quote = True
                quote_char = ch
            elif ch == " ":
                if current:
                    args.append(_auto_type(current))
                    current = ""
            else:
                current += ch

        if current:
            args.append(_auto_type(current))

        return args

    # -- Main loop ------------------------------------------
    async def run(self):
        """Main loop with auto-reconnect"""
        while True:
            if not await self.connect():
                log("*", "Retry in 5s...")
                await asyncio.sleep(5)
                continue

            if self.daemon:
                log("*", "Daemon mode (proxy + sync)")
                # Keep alive until disconnect
                while self.connected:
                    await asyncio.sleep(1)
            else:
                try:
                    await self.cli_loop()
                except (asyncio.CancelledError, OSError):
                    pass
                break

            if not self.connected:
                log("*", "Reconnecting...")
                await asyncio.sleep(2)


def _decode_screenshot(data, w, h, color, fmt, raw_size):
    """Save a decoded screenshot, letting the caller preserve raw data on failure."""
    if __package__:
        from .tela_screen import decode_screenshot
    else:
        from tela_screen import decode_screenshot
    try:
        img = decode_screenshot(data, w, h, color, fmt, raw_size)
    except (ImportError, ValueError, RuntimeError) as error:
        log("!", f"Screenshot decode failed: {error}")
        return None

    os.makedirs("screens", exist_ok=True)
    fname = os.path.join("screens", f"screen_{int(time.time())}.png")
    img.save(fname)
    return fname


def _auto_type(s):
    """Convert string to int/float if possible"""
    try:
        return int(s)
    except ValueError:
        pass
    try:
        return float(s)
    except ValueError:
        pass
    if s.lower() in ("true", "false"):
        return s.lower() == "true"
    return s


# -- Entry point ------------------------------------------------
async def main():
    parser = argparse.ArgumentParser(description="BLE Assistant for TelaOS")
    parser.add_argument("--scan", action="store_true", help="Scan BLE devices")
    parser.add_argument("--addr", "--address", type=str, help="Device MAC address")
    parser.add_argument("--daemon", action="store_true", help="No CLI, proxy + sync only")
    
    args = parser.parse_args()

    if args.scan:
        await BLEAssistant.scan()
        return

    assistant = BLEAssistant(address=args.addr, daemon=args.daemon)
    
    # Handle Ctrl+C
    loop = asyncio.get_event_loop()
    for sig in (signal.SIGINT, signal.SIGTERM):
        try:
            loop.add_signal_handler(sig, lambda: asyncio.ensure_future(shutdown(assistant)))
        except NotImplementedError:
            pass  # Windows

    await assistant.run()
    
    try:
        if assistant.client and assistant.connected:
            await assistant.client.disconnect()
    except Exception:
        pass
    
    log("*", "Done")


async def shutdown(assistant):
    try:
        if assistant.client and assistant.connected:
            await assistant.client.disconnect()
    except Exception:
        pass
    log("*", "Bye")
    os._exit(0)


if __name__ == "__main__":
    try:
        asyncio.run(main())
    except (KeyboardInterrupt, asyncio.CancelledError, SystemExit):
        pass
