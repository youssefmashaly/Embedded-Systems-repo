"""Phase 2 tests: access code login, static pages, and the code never appearing in frontend/."""
import pytest
from fastapi.testclient import TestClient
from starlette.websockets import WebSocketDisconnect

from backend.app import (ACCESS_CODE_ENV, FRONTEND_DIR, PROJECT_DIR, WS_CLOSE_NOT_LOGGED_IN,
                         create_app, load_access_code)
from backend.sim_pico import SimPico

TEST_CODE = "test-only-code-41"


def make_app(code):
    # The bridge is not started here (no "with" block): these tests only check the web layer.
    return create_app(lambda: SimPico(speed=1, seed=1), source="sim", access_code=code)


def test_login_accepts_configured_code():
    client = TestClient(make_app(TEST_CODE))
    assert client.get("/api/auth").json() == {"configured": True, "logged_in": False, "source": "sim"}
    r = client.post("/api/login", json={"code": TEST_CODE})
    assert r.status_code == 200 and r.json() == {"ok": True}
    assert TEST_CODE not in r.text and TEST_CODE not in r.headers.get("set-cookie", "")
    assert client.get("/api/auth").json()["logged_in"] is True
    assert client.get("/api/state").status_code == 200
    with client.websocket_connect("/ws") as ws:
        assert ws.receive_json()["type"] == "snapshot"


def test_login_refuses_wrong_code():
    client = TestClient(make_app(TEST_CODE))
    for bad in ["wrong", "", TEST_CODE + " ", TEST_CODE.upper()]:
        assert client.post("/api/login", json={"code": bad}).status_code == 401
    assert client.post("/api/login", json={"code": 1234}).status_code == 401
    assert client.post("/api/login", content="not json").status_code == 401
    assert client.get("/api/auth").json()["logged_in"] is False
    assert client.get("/api/state").status_code == 401


def test_everything_refused_when_no_code_configured():
    client = TestClient(make_app(None))
    assert client.get("/api/auth").json()["configured"] is False
    for attempt in ["", "anything", "None", "null"]:
        assert client.post("/api/login", json={"code": attempt}).status_code == 503
    assert client.get("/api/state").status_code == 401
    with client.websocket_connect("/ws") as ws:
        with pytest.raises(WebSocketDisconnect) as e:
            ws.receive_json()
        assert e.value.code == WS_CLOSE_NOT_LOGGED_IN


def test_data_refused_without_login_and_a_fake_cookie():
    client = TestClient(make_app(TEST_CODE))
    client.cookies.set("pairc_session", "made-up-token")
    assert client.get("/api/state").status_code == 401
    with client.websocket_connect("/ws") as ws:
        with pytest.raises(WebSocketDisconnect) as e:
            ws.receive_json()
        assert e.value.code == WS_CLOSE_NOT_LOGGED_IN


def test_logout_ends_the_session():
    client = TestClient(make_app(TEST_CODE))
    client.post("/api/login", json={"code": TEST_CODE})
    assert client.get("/api/state").status_code == 200
    client.post("/api/logout")
    assert client.get("/api/state").status_code == 401


def test_static_pages_are_served_without_cache():
    client = TestClient(make_app(TEST_CODE))
    page = client.get("/")
    assert page.status_code == 200 and "text/html" in page.headers["content-type"]
    assert 'src="app.js"' in page.text and 'href="styles.css"' in page.text
    for name in ["app.js", "styles.css", "index.html"]:
        r = client.get("/" + name)
        assert r.status_code == 200, name
        assert TEST_CODE not in r.text
    assert client.get("/api/auth").headers["cache-control"] == "no-store"


def test_access_code_not_in_frontend_files():
    codes = [TEST_CODE]
    real = load_access_code()                 # the team's code, if set on this laptop
    if real:
        codes.append(real)
    files = [f for f in FRONTEND_DIR.rglob("*") if f.is_file()]
    assert files, "frontend/ is empty"
    for f in files:
        text = f.read_text(encoding="utf-8", errors="ignore")
        for code in codes:
            assert code not in text, "access code found in %s" % f.name
    assert "access_code.local.txt" in (PROJECT_DIR / ".gitignore").read_text()


def test_load_access_code_env_then_file(tmp_path):
    f = tmp_path / "access_code.local.txt"
    assert load_access_code(env={}, path=f) is None                       # nothing set
    f.write_text("﻿from-file  \nsecond line\n", encoding="utf-8")    # BOM + spaces
    assert load_access_code(env={}, path=f) == "from-file"
    assert load_access_code(env={ACCESS_CODE_ENV: " from-env "}, path=f) == "from-env"
    f.write_text("   \n", encoding="utf-8")
    assert load_access_code(env={ACCESS_CODE_ENV: ""}, path=f) is None   # blank = not configured
