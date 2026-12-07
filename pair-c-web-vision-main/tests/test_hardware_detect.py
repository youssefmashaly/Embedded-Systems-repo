"""Hardware-detection helpers, tested with fake data (no Pico or camera needed)."""
import json

from backend.ports import PICO_VID, pick_pico_port
from tools.check_hardware import FAIL, NV, PASS, analyze_lines

HELLO = json.dumps({"type": "hello", "proto": 1, "board": "pico2", "fw": "0.1", "boot_id": 7})


def state(**kw):
    s = {"type": "state", "phase": "IDLE", "counts": [0, 0, 0], "total": 0, "selected_column": None,
         "motion": {"moving": False, "aligned": False, "fault": False, "distance_cm": 12.5, "target_cm": None},
         "drop_gate_open": False, "reset_gate_open": False, "error": None}
    s.update(kw)
    return json.dumps(s)


def by_name(rows):
    return {name: status for status, name, _ in rows}


def test_pick_single_pico():
    assert pick_pico_port([("COM3", "x", 0x1234, 1), ("COM5", "USB Serial", PICO_VID, 5)])[0] == "COM5"


def test_pick_refuses_to_guess():
    assert pick_pico_port([])[0] is None
    assert pick_pico_port([("COM3", "x", 0x1234, 1)])[0] is None
    assert pick_pico_port([("COM4", "a", PICO_VID, 1), ("COM5", "b", PICO_VID, 2)])[0] is None


def test_healthy_stream_passes():
    rows = by_name(analyze_lines([HELLO, "[ 1.0] boot", state(), state()]))
    assert rows["hello message"] == PASS and rows["state messages"] == PASS
    assert rows["Malformed lines"] == PASS and rows["Ultrasonic distance reported"] == PASS
    assert rows["Motor / servos / buzzer / buttons actually working"] == NV   # never claimed automatically


def test_silence_fails():
    assert analyze_lines([])[0][0] == FAIL


def test_garbage_and_missing_hello_fail():
    rows = by_name(analyze_lines(["{broken", state()]))
    assert rows["Malformed lines"] == FAIL and rows["hello message"] == FAIL


def test_fault_and_null_distance_reported():
    s = json.loads(state())
    s["motion"]["fault"] = True
    s["motion"]["distance_cm"] = None
    rows = by_name(analyze_lines([HELLO, json.dumps(s)]))
    assert rows["Motor fault flag"] == FAIL and rows["Ultrasonic distance reported"] == NV


def test_bad_state_fields_fail():
    rows = by_name(analyze_lines([HELLO, state(counts=[1, 2])]))
    assert rows["state messages"] == FAIL and rows["state fields"] == FAIL
