"""A real TCP socket carries the same authoritative Pico lines as USB."""
import json
import socket
import threading
import time
import uuid

from fastapi.testclient import TestClient

from backend.app import create_app
from backend.pico_bridge import WifiInboundServer


def test_wifi_listener_reaccepts_after_disconnect_and_frames_lines():
    server = WifiInboundServer("127.0.0.1", 0)
    try:
        for number in (1, 2):
            with socket.create_connection(("127.0.0.1", server.port), timeout=2) as pico:
                link = server.accept()
                pico.sendall(("line-%d\nsecond\n" % number).encode())
                assert link.read_line(.5) == "line-%d\n" % number
                assert link.read_line(.5) == "second\n"
                link.write_line("telemetry on")
                assert pico.recv(128) == b"telemetry on\n"
                link.close()
    finally:
        server.close()


def test_inbound_wifi_is_real_pico_transport_with_ack_and_no_optimism():
    server = WifiInboundServer("127.0.0.1", 0)
    sent = []
    stop = threading.Event()

    def pico():
        with socket.create_connection(("127.0.0.1", server.port), timeout=3) as sock:
            sock.settimeout(.2)
            sock.sendall(b'{"type":"hello","proto":1,"board":"pico_w","boot_id":71,"fw":"team71-ms3-rtos","bench_proto":2}\n')
            sock.sendall(b'{"type":"state","proto":1,"boot_id":71,"phase":"HOMING","selected_column":0,"counts":[0,0,0],"total":0,"motion":{"moving":false,"fault":false,"pwm_pct":0,"gp18_high":false}}\n')
            pending = b""
            while not stop.is_set():
                try:
                    pending += sock.recv(512)
                except socket.timeout:
                    continue
                except OSError:
                    break
                while b"\n" in pending:
                    raw, pending = pending.split(b"\n", 1)
                    line = raw.decode("utf-8")
                    sent.append(line)
                    if line == "buzz test":
                        sock.sendall(b"[CMD] buzzer test requested (GP19 PWM)\n")
                    elif line.startswith('{"type":"control"'):
                        req = json.loads(line)
                        ack = {"type": "control_ack", "proto": 1, "boot_id": 71,
                               "command_id": req["command_id"], "action": req["action"],
                               "accepted": False, "reason": "NOT_HOMED", "phase": "HOMING",
                               "selected_column": 0, "counts": [0, 0, 0], "total": 0}
                        sock.sendall((json.dumps(ack, separators=(",", ":")) + "\n").encode())

    app = create_app(server.accept, source="pico", access_code="test",
                     link_name="Wi-Fi TCP test", transport_kind="wifi", wifi_server=server)
    with TestClient(app) as client:
        assert client.post("/api/login", json={"code": "test"}).status_code == 200
        thread = threading.Thread(target=pico, daemon=True)
        thread.start()
        try:
            for _ in range(150):
                state = client.get("/api/state").json()
                if state["control_ready"]:
                    break
                time.sleep(.02)
            assert state["source"] == "pico" and state["transport"] == "wifi"
            assert state["control_ready"] and state["state"]["counts"] == [0, 0, 0]
            buzz = client.post("/api/hardware-test", json={"action": "buzzer",
                               "request_id": str(uuid.uuid4())}).json()
            assert buzz["accepted"] and buzz["status"] == "queued"
            command = client.post("/api/control", json={"action": "column_2",
                                  "request_id": str(uuid.uuid4())}).json()
            assert command["accepted"] is False and command["reason"] == "NOT_HOMED"
            assert any(line.startswith('{"type":"control"') for line in sent)
            assert "buzz test" in sent
        finally:
            stop.set()
            thread.join(timeout=2)
