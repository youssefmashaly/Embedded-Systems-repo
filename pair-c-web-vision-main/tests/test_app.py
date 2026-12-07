"""Tests for backend/app.py: WebSocket + /api/state, using the simulator."""
import time

from fastapi.testclient import TestClient

from backend.app import create_app
from backend.sim_pico import SimPico


TEST_CODE = "test-only-code"   # used only inside tests; the team's real code is never in git


class LoggedInClient(TestClient):
    """TestClient that logs in with the test access code when the app starts (Phase 2 added login)."""

    def __enter__(self):
        client = super().__enter__()
        assert client.post("/api/login", json={"code": TEST_CODE}).status_code == 200
        return client


def make_client(sims):
    def opener():
        sims.append(SimPico(speed=20, seed=21))
        return sims[-1]
    return LoggedInClient(create_app(opener, source="sim", access_code=TEST_CODE))


def wait_for_state(client, timeout=5.0):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        snap = client.get("/api/state").json()
        if snap["state"] is not None:
            return snap
        time.sleep(0.05)
    raise AssertionError("no state arrived")


def test_api_state_reports_simulator():
    sims = []
    with make_client(sims) as client:
        snap = wait_for_state(client)
        assert snap["source"] == "sim" and snap["connected"] is True
        assert snap["boot_id"] == sims[0].boot_id


def test_websocket_sends_full_state_on_connect_and_ignores_browser():
    sims = []
    with make_client(sims) as client:
        wait_for_state(client)
        with client.websocket_connect("/ws") as ws:
            first = ws.receive_json()
            assert first["type"] == "snapshot" and first["source"] == "sim"
            assert first["state"] is not None          # full state right away
            ws.send_text('{"type":"validation_result","request_id":1,"result":"valid"}')
            ws.send_text("press drop please")
            ws.receive_json()                          # updates keep coming
        # "refresh": a second browser connects and just gets the latest state
        with client.websocket_connect("/ws") as ws2:
            assert ws2.receive_json()["state"] is not None
        assert sims[0].received == []                  # browser input never reached the machine
        assert len(sims) == 1                          # reconnecting did not restart the link
