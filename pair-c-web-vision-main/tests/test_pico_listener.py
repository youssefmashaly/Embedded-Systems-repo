"""Tests for backend/pico_listener.py (Wi-Fi path, R3) with a FAKE Pico socket client on localhost.
No camera, no Pico: the validator here is a scripted stand-in for CameraValidator, so these tests check the
link rules (ids, duplicates, stale boots, garbage, deadline), never the picture check itself."""
import asyncio
import json
import socket
import threading
import time

import pytest

from backend.pico_listener import (PicoListener, SharedValidator, check_listener_reachable, parse_listen)
from tools.check_hardware import FAIL, PASS, check_tcp_listener

BOOT = 4242


def scripted(results, delay=0.0, calls=None):
    """validator(request_id) -> results[request_id] (a dict, an exception, or a raw value)."""
    def v(request_id):
        if calls is not None:
            calls.append(request_id)
        if delay:
            time.sleep(delay)
        r = results.get(request_id, {"result": "error", "reason": "no script"})
        if isinstance(r, Exception):
            raise r
        return r
    return v


async def fake_pico(port, lines, expect=1, timeout=2.0):
    """Connect like the Pico, send raw lines, collect reply lines (until `expect` or the timeout)."""
    reader, writer = await asyncio.open_connection("127.0.0.1", port)
    for ln in lines:
        writer.write(ln if isinstance(ln, bytes) else (ln + "\n").encode())
    await writer.drain()
    got = []
    try:
        while len(got) < expect:
            raw = await asyncio.wait_for(reader.readline(), timeout)
            if not raw:
                break
            got.append(json.loads(raw))
    except asyncio.TimeoutError:
        pass
    writer.close()
    return got


def hello(boot=BOOT):
    return json.dumps({"type": "hello", "proto": 1, "board": "pico_w", "boot_id": boot})


def req(rid, boot=BOOT, session=BOOT):
    return json.dumps({"type": "event", "name": "validation_requested", "boot_id": boot,
                       "session_id": session, "request_id": rid})


def run(validator, lines, expect=1, deadline=2.0, timeout=2.0):
    async def go():
        lst = PicoListener(validator, "127.0.0.1", 0, deadline_s=deadline)
        port = await lst.start()
        try:
            got = await fake_pico(port, lines, expect, timeout)
        finally:
            await lst.stop()
        return lst, got
    return asyncio.run(go())


@pytest.mark.parametrize("word", ["valid", "invalid", "error"])
def test_answer_echoes_ids(word):
    lst, got = run(scripted({7: {"result": word, "reason": "scripted"}}), [hello(), req(7)])
    assert len(got) == 1
    a = got[0]
    assert a == {"type": "validation_result", "request_id": 7, "session_id": BOOT, "boot_id": BOOT,
                 "result": word, "reason": "scripted"}
    assert lst.answered == 1


def test_validator_crash_or_bad_word_is_error_never_valid():
    lst, got = run(scripted({1: RuntimeError("camera unplugged"), 2: {"result": "VALID"}, 3: "nonsense"}),
                   [hello(), req(1), req(2), req(3)], expect=3)
    assert [g["result"] for g in got] == ["error", "error", "error"]
    assert "crashed" in got[0]["reason"]


def test_deadline_gives_error():
    lst, got = run(scripted({5: {"result": "valid"}}, delay=0.5), [hello(), req(5)], deadline=0.1)
    assert got and got[0]["result"] == "error" and "longer" in got[0]["reason"]


def test_duplicate_request_answered_once():
    calls = []
    lst, got = run(scripted({9: {"result": "invalid"}}, calls=calls), [hello(), req(9), req(9), req(9)],
                   expect=3, timeout=0.5)
    assert len(got) == 1 and lst.duplicates == 2 and calls == [9]


def test_stale_boot_ignored():
    lst, got = run(scripted({4: {"result": "valid"}}), [hello(), req(4, boot=BOOT - 1, session=BOOT - 1)],
                   timeout=0.5)
    assert got == [] and lst.stale == 1


def test_new_hello_new_boot_resets_answered():
    lst, got = run(scripted({1: {"result": "invalid"}}), [hello(1), req(1, 1, 1), hello(2), req(1, 2, 2)],
                   expect=2)
    assert [g["boot_id"] for g in got] == [1, 2]


def test_garbage_oversize_and_bad_ids_survive():
    lines = ["[S] IDLE debug line", "{not json", "{\"no_type\":1}",
             json.dumps({"type": "event", "name": "validation_requested", "boot_id": BOOT, "request_id": "7"}),
             json.dumps({"type": "event", "name": "validation_requested", "boot_id": BOOT, "request_id": 0}),
             b"{" + b"x" * 3000 + b"\n",
             hello(), req(11)]
    lst, got = run(scripted({11: {"result": "valid", "reason": "ok"}}), lines)
    assert len(got) == 1 and got[0]["request_id"] == 11 and got[0]["result"] == "valid"
    assert lst.malformed >= 4 and lst.oversize == 1


def test_partial_line_then_close_is_harmless():
    lst, got = run(scripted({}), [hello(), b'{"type":"event","name":"validation_req'], timeout=0.3)
    assert got == [] and lst.answered == 0


def test_shared_validator_runs_once_for_both_channels():
    calls = []
    shared = SharedValidator(scripted({3: {"result": "invalid"}}, delay=0.05, calls=calls))
    shared.boot_id_source = lambda: BOOT
    out = []
    t = [threading.Thread(target=lambda: out.append(shared(3))),           # USB bridge path (no boot arg)
         threading.Thread(target=lambda: out.append(shared(3, BOOT)))]     # Wi-Fi listener path
    for x in t:
        x.start()
    for x in t:
        x.join()
    assert calls == [3] and shared.runs == 1 and out[0] == out[1] == {"result": "invalid"}
    assert shared(3, BOOT + 1) is not None and calls == [3, 3]            # other boot = new check


def test_parse_listen():
    assert parse_listen("0.0.0.0:5005") == ("0.0.0.0", 5005)
    for bad in ("5005", ":5005", "host:x", "h:0", "h:70000", None):
        with pytest.raises(ValueError):
            parse_listen(bad)


def test_check_hardware_reports_listener_reachable_or_not():
    srv = socket.socket()
    srv.bind(("127.0.0.1", 0))
    srv.listen(8)
    port = srv.getsockname()[1]
    try:
        ok, detail = check_listener_reachable("127.0.0.1", port, 1.0)
        assert ok and str(port) in detail
        assert check_tcp_listener("0.0.0.0:%d" % port)[0] == PASS
    finally:
        srv.close()
    assert check_tcp_listener("127.0.0.1:%d" % port, timeout_s=0.5)[0] == FAIL
    assert check_tcp_listener("nonsense")[0] == FAIL


def test_app_with_pico_listen_serves_wifi_and_shares_the_validator():
    from fastapi.testclient import TestClient
    from backend.app import create_app
    from backend.sim_pico import SimPico
    calls = []
    app = create_app(lambda: SimPico(speed=1.0), source="sim", access_code="t",
                     validator=scripted({21: {"result": "invalid", "reason": "scripted"}}, calls=calls),
                     pico_listen=("127.0.0.1", 0))
    with TestClient(app):
        lst = app.state.listener
        assert isinstance(lst.validator, SharedValidator) and lst.port != 0
        got = asyncio.run(fake_pico(lst.port, [hello(), req(21)]))
    assert got and got[0]["result"] == "invalid" and got[0]["request_id"] == 21 and calls == [21]


def test_app_without_pico_listen_is_unchanged():
    from backend.app import create_app
    from backend.sim_pico import SimPico
    v = scripted({})
    app = create_app(lambda: SimPico(speed=1.0), source="sim", access_code="t", validator=v)
    assert app.state.listener is None and app.state.bridge.validator is v
