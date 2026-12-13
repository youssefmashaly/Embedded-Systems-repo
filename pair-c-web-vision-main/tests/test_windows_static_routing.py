"""Static routing must remain usable when Windows rejects a URL as a filename."""

from fastapi.testclient import TestClient

from backend.app import create_app


def client():
    # No lifespan: opening a COM port is outside a static-route test.
    return TestClient(create_app(lambda: None, source="pico", access_code="test-code"))


def test_site_and_assets_load_in_live_pico_mode():
    web = client()
    for path, content_type in (
        ("/", "text/html"),
        ("/index.html", "text/html"),
        ("/styles.css", "text/css"),
        ("/app.js", "javascript"),
        ("/fonts/figtree-latin-wght-normal.woff2", "font/woff2"),
    ):
        response = web.get(path)
        assert response.status_code == 200, path
        assert content_type in response.headers["content-type"], path
        assert response.headers["cache-control"] == "no-store"
    assert "Surgical Image Reconstruction" in web.get("/").text


def test_windows_invalid_static_paths_return_404_not_500():
    web = client()
    for path in ("/**", "/%2A%2A", "/fonts/%2A%2A", "/%3Cbad%3E", "/%7C"):
        assert web.get(path).status_code == 404, path
    assert web.get("/does-not-exist.js").status_code == 404


def test_static_guard_leaves_api_authentication_and_no_vision_state_intact():
    web = client()
    assert web.get("/api/auth").json() == {
        "configured": True, "logged_in": False, "source": "pico"
    }
    assert web.get("/api/state").status_code == 401
    assert web.post("/api/control", json={}).status_code == 401
    assert web.post("/api/login", json={"code": "test-code"}).status_code == 200
    state = web.get("/api/state").json()
    assert state["source"] == "pico"
    assert state["camera_readiness"] == "DISABLED"
