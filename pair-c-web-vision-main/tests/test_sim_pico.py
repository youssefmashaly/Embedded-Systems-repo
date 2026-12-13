"""Tests for the simulator itself: does it follow the protocol and play a full game?"""
import json
import time

from backend.sim_pico import SimPico
from backend.state import parse_line

SPEED = 200.0   # 200x faster than real time


def read_until(sim, pred, real_timeout=10.0):
    """Read lines until pred(msg) is true. Returns (msg, all_json_messages)."""
    seen = []
    end = time.monotonic() + real_timeout
    while time.monotonic() < end:
        line = sim.read_line(0.05)
        if not line:
            continue
        kind, msg = parse_line(line)
        assert kind in ("json", "debug"), "simulator sent a bad line: %r" % line
        if kind == "json":
            seen.append(msg)
            if pred(msg):
                return msg, seen
    raise AssertionError("condition not reached")


def is_request(m):
    return m["type"] == "event" and m.get("name") == "validation_requested"


def test_hello_first_with_boot_id():
    sim = SimPico(speed=SPEED, seed=1)
    msg, _ = read_until(sim, lambda m: True)
    assert msg["type"] == "hello" and isinstance(msg["boot_id"], int)


def test_interactive_column_targets_match_configured_home_offsets():
    for column, target in ((1, 0.60), (2, 7.60), (3, 13.90)):
        sim = SimPico(speed=SPEED, seed=column, interactive=True)
        sim.write_line(json.dumps({"type": "control", "boot_id": sim.boot_id,
                                   "command_id": 1, "action": f"column_{column}"}))
        state, _ = read_until(sim, lambda m: m["type"] == "state" and
                             m["phase"] == "MOVING")
        assert state["motion"]["target_cm"] == target
        assert state["motion"]["distance_cm"] is None


def test_full_game_of_nine_then_win_on_valid():
    sim = SimPico(speed=SPEED, seed=1)
    req, seen = read_until(sim, is_request)
    states = [m for m in seen if m["type"] == "state"]
    assert all(m["boot_id"] == req["boot_id"] for m in states)
    full = [m for m in states if m["phase"] == "FULL"][-1]
    assert full["counts"] == [3, 3, 3] and full["total"] == 9
    assert states[-1]["phase"] == "VALIDATING" and states[-1]["pending_request_id"] == req["request_id"]
    # counts never go above 3 and total always = sum
    assert all(max(m["counts"]) <= 3 and m["total"] == sum(m["counts"]) for m in states)
    sim.write_line(json.dumps({"type": "validation_result", "request_id": req["request_id"],
                               "result": "valid"}))
    read_until(sim, lambda m: m["type"] == "state" and m["phase"] == "WIN")


def test_stale_result_is_blocked_and_timeout_gives_camera_error():
    sim = SimPico(speed=SPEED, seed=2)
    req, _ = read_until(sim, is_request)
    sim.write_line(json.dumps({"type": "validation_result", "request_id": req["request_id"] + 99,
                               "result": "valid"}))
    read_until(sim, lambda m: m["type"] == "state" and m["blocked"] == "STALE_RESULT")
    # nobody answers -> 15 sim-seconds later CAMERA_ERROR, never WIN
    m, seen = read_until(sim, lambda m: m["type"] == "state" and m["phase"] in ("CAMERA_ERROR", "WIN"))
    assert m["phase"] == "CAMERA_ERROR"


def test_heartbeat_while_waiting():
    # At 200x, one 5 ms read poll can advance a full simulated second and
    # coalesce heartbeats. Use a slower clock to measure their cadence.
    sim = SimPico(speed=40.0, seed=3)
    read_until(sim, is_request)
    # while VALIDATING nothing changes, but heartbeat states must keep coming
    t0 = sim.now()
    _, seen = read_until(sim, lambda m: m["type"] == "state" and sim.now() - t0 > 5)
    assert len([m for m in seen if m["type"] == "state"]) >= 4


def test_garbage_option_produces_malformed_lines():
    sim = SimPico(speed=SPEED, garbage_every=3, seed=4)
    lines = [sim.read_line(0.05) for _ in range(20)]
    assert any(l and parse_line(l)[0] == "malformed" for l in lines)
