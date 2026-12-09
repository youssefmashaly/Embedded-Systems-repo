"""
pico_listener.py - OPTIONAL Wi-Fi path: a TCP server the Pico W connects to (Team 71 MS3, readiness phase R3).

    python -m backend.app --port COM5 --pico-listen 0.0.0.0:5005     USB dashboard + Wi-Fi camera link
    python -m backend.app --pico-listen 0.0.0.0:5005                 simulator dashboard + Wi-Fi camera link

The Pico (TCP client) sends the same JSON lines as on USB:
    {"type":"hello","proto":1,"board":"pico_w","boot_id":B,...}
    {"type":"event","name":"validation_requested","boot_id":B,"session_id":S,"request_id":R}
and we answer with ONE line per request, echoing its ids:
    {"type":"validation_result","request_id":R,"session_id":S,"boot_id":B,"result":"valid|invalid|error","reason":"..."}

The answer comes from the SAME validator the USB bridge uses (CameraValidator: a fresh camera frame checked
against the reference). Nothing here decides "valid" by itself. Any problem (validator crash, deadline,
unknown result word) is answered as "error", never "valid".

Rules (same as docs/COMMUNICATION_PROTOCOL.md section 4):
  - only lines starting with '{' are protocol; other lines are ignored; malformed/oversize lines are counted;
  - a request from an older boot than this connection's hello is ignored (stale);
  - a request id already answered in this boot is ignored (duplicate);
  - one validation at a time (per connection, and across USB + Wi-Fi through SharedValidator).
"""

import asyncio
import json
import threading
from collections import OrderedDict

from backend.pico_bridge import VALIDATION_DEADLINE_S
from backend.state import parse_line

MAX_LINE = 512                  # protocol: max line length (bytes)
REASON_MAX = 60


def parse_listen(text):
    """'0.0.0.0:5005' -> ('0.0.0.0', 5005). Raises ValueError with a readable message."""
    if not isinstance(text, str) or ":" not in text:
        raise ValueError("use HOST:PORT, e.g. 0.0.0.0:5005")
    host, _, port = text.rpartition(":")
    if not host:
        raise ValueError("missing host in %r (use 0.0.0.0 to accept the Pico on any network)" % text)
    try:
        p = int(port)
    except ValueError:
        raise ValueError("port must be a number in %r" % text)
    if not 1 <= p <= 65535:
        raise ValueError("port must be 1..65535")
    return host, p


class SharedValidator:
    """Wraps the real validator so a request that reaches the laptop on BOTH channels (USB and Wi-Fi)
    is checked ONCE: one camera frame, one result, sent back on every channel that asked.
    Calls are serialized (one validation at a time). Results are kept for the last few (boot, request)."""

    KEEP = 16

    def __init__(self, validator):
        self.inner = validator
        self._lock = threading.Lock()
        self._cache = OrderedDict()
        self.runs = 0
        self._boot_source = lambda: None

    # create_app() sets boot_id_source on the validator; pass it on to the real one (log file names)
    @property
    def boot_id_source(self):
        return self._boot_source

    @boot_id_source.setter
    def boot_id_source(self, fn):
        self._boot_source = fn
        if hasattr(self.inner, "boot_id_source"):
            self.inner.boot_id_source = fn

    def __call__(self, request_id, boot_id=None):
        if boot_id is None:
            boot_id = self._boot_source()
        key = (boot_id, request_id)
        with self._lock:
            if key in self._cache:
                return self._cache[key]
            self.runs += 1
            out = self.inner(request_id)
            self._cache[key] = out
            while len(self._cache) > self.KEEP:
                self._cache.popitem(last=False)
            return out


def _call_validator(validator, request_id, boot_id):
    if isinstance(validator, SharedValidator):
        return validator(request_id, boot_id)
    return validator(request_id)


class PicoListener:
    def __init__(self, validator, host="0.0.0.0", port=5005, deadline_s=VALIDATION_DEADLINE_S, log=None):
        self.validator = validator
        self.host, self.port = host, port
        self.deadline = deadline_s
        self.log = log or (lambda text: None)
        self.server = None
        # counters (shown in the terminal / tests)
        self.connections = 0
        self.answered = 0
        self.duplicates = 0
        self.stale = 0
        self.malformed = 0
        self.oversize = 0
        self.sent = []                  # every line we wrote (tests / debug)

    async def start(self):
        self.server = await asyncio.start_server(self._client, self.host, self.port, limit=MAX_LINE + 2)
        self.port = self.server.sockets[0].getsockname()[1]          # real port if 0 was asked
        self.log("Wi-Fi camera link: listening on %s:%d for the Pico W" % (self.host, self.port))
        return self.port

    async def stop(self):
        if self.server is not None:
            self.server.close()
            await self.server.wait_closed()
            self.server = None

    async def _readline(self, reader):
        """One line, or None at end of stream. Oversize lines are dropped whole and counted."""
        while True:
            try:
                raw = await reader.readuntil(b"\n")
            except asyncio.IncompleteReadError:
                return None                                  # connection closed (partial line dropped)
            except asyncio.LimitOverrunError as e:
                self.oversize += 1
                await reader.readexactly(e.consumed)         # throw away what we have ...
                while True:                                  # ... and the rest of that line
                    try:
                        await reader.readuntil(b"\n")
                        break
                    except asyncio.LimitOverrunError as e2:
                        await reader.readexactly(e2.consumed)
                    except asyncio.IncompleteReadError:
                        return None
                continue
            return raw.decode("utf-8", errors="replace")

    async def _client(self, reader, writer):
        self.connections += 1
        peer = writer.get_extra_info("peername")
        self.log("Wi-Fi camera link: Pico connected from %s" % (peer[0] if peer else "?"))
        boot = None
        answered = set()
        try:
            while True:
                line = await self._readline(reader)
                if line is None:
                    break
                kind, val = parse_line(line)
                if kind == "malformed":
                    self.malformed += 1
                    continue
                if kind != "json":
                    continue                                 # empty / debug line
                if val["type"] == "hello":
                    b = val.get("boot_id")
                    if b != boot:
                        boot, answered = b, set()
                    continue
                if val["type"] != "event" or val.get("name") != "validation_requested":
                    continue
                rid, bid = val.get("request_id"), val.get("boot_id")
                sid = val.get("session_id", bid)
                if not isinstance(rid, int) or isinstance(rid, bool) or rid <= 0:
                    self.malformed += 1
                    continue
                if boot is not None and bid is not None and bid != boot:
                    self.stale += 1                          # request from an older boot / other device
                    continue
                if rid in answered:
                    self.duplicates += 1
                    continue
                answered.add(rid)
                result, reason = await self._validate(rid, bid)
                reply = {"type": "validation_result", "request_id": rid, "result": result,
                         "reason": reason[:REASON_MAX]}
                if sid is not None:
                    reply["session_id"] = sid
                if bid is not None:
                    reply["boot_id"] = bid
                text = json.dumps(reply, separators=(",", ":"))
                writer.write((text + "\n").encode("utf-8"))
                await writer.drain()
                self.sent.append(text)
                self.answered += 1
        except (ConnectionError, OSError):
            pass
        finally:
            self.log("Wi-Fi camera link: Pico disconnected")
            try:
                writer.close()
            except Exception:
                pass

    async def _validate(self, request_id, boot_id):
        """Run the (shared) validator with the deadline. Any failure -> "error", never "valid"."""
        try:
            out = await asyncio.wait_for(asyncio.to_thread(_call_validator, self.validator, request_id, boot_id),
                                         self.deadline)
        except asyncio.TimeoutError:
            return "error", "validation took longer than %.0f s" % self.deadline
        except Exception as e:
            return "error", "validator crashed: %s" % (e,)
        if not isinstance(out, dict):
            return "error", "validator returned no result"
        result = out.get("result")
        if result not in ("valid", "invalid", "error"):
            return "error", "validator returned %r" % (result,)
        return result, str(out.get("reason") or "")


def check_listener_reachable(host, port, timeout_s=2.0):
    """Used by tools/check_hardware.py: can we open a TCP connection to the listener?
    Returns (ok, detail). Connects and closes at once; sends nothing."""
    import socket
    target = "127.0.0.1" if host in ("0.0.0.0", "") else host
    try:
        with socket.create_connection((target, port), timeout=timeout_s):
            return True, "%s:%d accepts connections" % (target, port)
    except OSError as e:
        return False, "%s:%d not reachable (%s) - is the backend running with --pico-listen?" % (
            target, port, e.__class__.__name__)
