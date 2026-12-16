"""Wi-Fi link lifecycle against a fake Pico that behaves like Team 71's firmware.

connect -> hello -> backend subscribes ("telemetry on", renewed) -> 1 Hz idle state lines of a
realistic size (> 4 KB, like the real auto-rail/game JSON) -> link stays LIVE well past the 6 s
Wi-Fi timeout -> Pico drops the socket -> backend notices -> Pico reconnects -> LIVE again.
And the negative case: a Pico whose state lines stop is NOT kept LIVE (6 s timeout stays).
Real sockets, real time (about 25 s).
"""
import json
import socket
import threading
import time

from fastapi.testclient import TestClient

from backend.app import create_app
from backend.pico_bridge import WifiInboundServer

LEASE_S = 5.0     # firmware DIAG_TELEMETRY_LEASE_MS
STATE_EVERY_S = 1.0


def state_line(boot_id, seq):
    msg = {"type": "state", "proto": 1, "boot_id": boot_id, "t_ms": 1000000 + seq,
           "phase": "IDLE", "selected_column": 0, "counts": [0, 0, 0], "total": 0,
           "motion": {"moving": False, "fault": False, "pwm_pct": 0, "gp18_high": False},
           # padding stands in for the auto_rail/game/demo/reset objects: the real line is ~4-4.3 KB
           "auto_rail": {"phase": "IDLE", "reason": "IDLE", "route_block": ["NO_STATUS"] * 4,
                         "pad": "x" * 4600}}
    line = json.dumps(msg, separators=(",", ":")) + "\n"
    assert len(line) > 4096
    return line.encode()


class FakePico:
    """Firmware behaviour: hello on connect; state at 1 Hz only while the lease is renewed."""

    def __init__(self, port, boot_id=71):
        self.port, self.boot_id = port, boot_id
        self.mute = threading.Event()        # stop sending state (lease ignored) - negative test
        self.stop = threading.Event()
        self.sessions = 0
        self.received = []
        self.sock = None
        self.thread = None

    def start(self):
        self.stop.clear()
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def drop(self):
        """Pico-side close (e.g. Wi-Fi rejoin): the session ends, the task reconnects later."""
        self.stop.set()
        self.thread.join(timeout=3)

    def _run(self):
        sock = socket.create_connection(("127.0.0.1", self.port), timeout=3)
        self.sessions += 1
        sock.settimeout(0.05)
        sock.sendall(('{"type":"hello","proto":1,"board":"pico_w","boot_id":%d,'
                      '"fw":"team71-ms3-rtos","bench_proto":2}\n' % self.boot_id).encode())
        renewed, last_state, seq, pending = None, 0.0, 0, b""
        try:
            while not self.stop.is_set():
                try:
                    data = sock.recv(512)
                    if not data:
                        break
                    pending += data
                except socket.timeout:
                    pass
                while b"\n" in pending:
                    raw, pending = pending.split(b"\n", 1)
                    line = raw.decode()
                    self.received.append(line)
                    if line == "telemetry on":
                        renewed = time.monotonic()
                now = time.monotonic()
                leased = renewed is not None and now - renewed <= LEASE_S
                if leased and not self.mute.is_set() and now - last_state >= STATE_EVERY_S:
                    seq += 1
                    sock.sendall(state_line(self.boot_id, seq))
                    last_state = now
        finally:
            try:
                sock.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
            sock.close()


def wait_for(client, pred, timeout):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        snap = client.get("/api/state").json()
        if pred(snap):
            return snap
        time.sleep(0.05)
    return None


def live(snap):
    return snap["connected"] and snap["control_ready"] and snap["transport"] == "wifi"


def test_wifi_connect_hello_idle_telemetry_sustained_then_reconnect():
    server = WifiInboundServer("127.0.0.1", 0)
    app = create_app(server.accept, source="pico", access_code="test",
                     link_name="Wi-Fi TCP test", transport_kind="wifi", wifi_server=server)
    pico = FakePico(server.port)
    with TestClient(app) as client:
        assert client.post("/api/login", json={"code": "test"}).status_code == 200
        pico.start()
        try:
            assert wait_for(client, live, 5), "never became LIVE after hello"
            # sustained: 9 s idle (> the 6 s Wi-Fi timeout), LIVE at every sample
            end = time.monotonic() + 9.0
            while time.monotonic() < end:
                snap = client.get("/api/state").json()
                assert live(snap), snap["link"]
                time.sleep(0.25)
            assert pico.received.count("telemetry on") >= 3      # the lease really is renewed

            # Pico-side drop: backend sees the close; Pico reconnects; LIVE again without restart
            pico.drop()
            assert wait_for(client, lambda s: not s["connected"], 4), "dead link still shown LIVE"
            pico.start()
            snap = wait_for(client, live, 6)
            assert snap is not None and pico.sessions == 2, "did not recover after reconnect"

            # negative: state lines stop while the socket stays open -> NOT kept LIVE
            pico.mute.set()
            gone = wait_for(client, lambda s: not s["connected"], 5)
            assert gone is not None
            gone = wait_for(client, lambda s: "no Wi-Fi telemetry for 6 s" in (s["link"] or "") or
                            any("no Wi-Fi telemetry for 6 s" in str(e) for e in s["events"]), 9)
            assert gone is not None, "a silent Pico must be disconnected by the 6 s timeout"
        finally:
            pico.stop.set()
            if pico.thread:
                pico.thread.join(timeout=3)
            server.close()
