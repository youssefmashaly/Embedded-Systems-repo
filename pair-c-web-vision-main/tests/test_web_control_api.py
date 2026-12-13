"""HTTP-to-USB control tests (run by pytest when FastAPI/httpx are installed)."""
import time
import uuid

from fastapi.testclient import TestClient

from backend.app import create_app
from tests.test_web_control_bridge import EchoPort


def ready(client):
    for _ in range(100):
        if client.get("/api/state").json()["connected"]:
            return
        time.sleep(.01)
    raise AssertionError("no Pico state")


def test_six_controls_are_forwarded_and_duplicate_posts_are_idempotent():
    port = EchoPort()
    app = create_app(lambda: port, source="pico", access_code="test-only")
    with TestClient(app) as client:
        assert client.post("/api/login", json={"code": "test-only"}).status_code == 200
        ready(client)
        assert port.telemetry_subscriptions >= 1
        for action in ("column_1", "column_2", "column_3", "drop", "confirm", "start_over"):
            body = {"action": action, "request_id": str(uuid.uuid4())}
            first = client.post("/api/control", json=body).json()
            again = client.post("/api/control", json=body).json()
            assert first == again
            assert first["accepted"] == (action != "drop")
        assert len(port.sent) == 6
        assert app.state.store.last_control["action"] == "start_over"


def test_disconnected_invalid_and_unauthenticated_controls_do_not_write():
    port = EchoPort()
    with TestClient(create_app(lambda: port, source="pico", access_code="test-only")) as client:
        body = {"action": "drop", "request_id": str(uuid.uuid4())}
        assert client.post("/api/control", json=body).status_code == 401
        assert client.post("/api/login", json={"code": "test-only"}).status_code == 200
        assert client.post("/api/control", json=dict(body, action="motor_on")).status_code == 400
        ready(client)
        port.closed = True
        # A missing live state must never be treated as a successful hardware action.
        client.app.state.store.connected = False
        assert client.post("/api/control", json=body).json()["accepted"] is False
        assert port.sent == []
