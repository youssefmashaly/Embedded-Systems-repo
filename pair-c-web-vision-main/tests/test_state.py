"""Tests for backend/state.py (pure logic, fake times, no network)."""
import json

from backend.state import MachineStore, parse_line, MAX_LINE_BYTES


def state_msg(boot=7, phase="READY", counts=(0, 0, 0), **extra):
    m = {"type": "state", "proto": 1, "boot_id": boot, "phase": phase,
         "selected_column": 1, "counts": list(counts), "total": sum(counts)}
    m.update(extra)
    return json.dumps(m)


def hello(boot=7):
    return json.dumps({"type": "hello", "proto": 1, "board": "pico2", "boot_id": boot})


def req(rid, boot=7):
    return json.dumps({"type": "event", "name": "validation_requested", "boot_id": boot, "request_id": rid})


def test_parse_line_kinds():
    assert parse_line("") == ("empty", None)
    assert parse_line("[  1.234] FSM -> READY")[0] == "debug"
    assert parse_line("{not json")[0] == "malformed"
    assert parse_line("{}")[0] == "malformed"                 # no type
    assert parse_line('{"type":"state"' + " " * MAX_LINE_BYTES + "}")[0] == "malformed"   # too long
    assert parse_line('{"type":"hello"}\n') == ("json", {"type": "hello"})


def test_hello_then_state_replaces_everything():
    s = MachineStore("sim")
    s.handle_line(hello(7), 0.0)
    assert s.boot_id == 7 and s.state is None
    s.handle_line(state_msg(7, counts=(1, 0, 2)), 0.1)
    assert s.state["counts"] == [1, 0, 2] and s.connected
    s.handle_line(state_msg(7, phase="MOVING", counts=(1, 1, 2)), 0.2)
    assert s.state["phase"] == "MOVING" and s.state["total"] == 4


def test_malformed_lines_are_counted_and_do_not_crash():
    s = MachineStore("sim")
    s.handle_line(state_msg(7), 0.0)
    bad = ["{oops", "{}", '{"type":"state","phase":"READY"}',            # missing counts
           '{"type":"state","phase":"READY","counts":[1,2],"total":3}',   # 2 counts
           '{"type":"state","phase":"READY","counts":[true,0,0],"total":1}',
           '{"type":"hello"}',                                             # hello without boot_id
           "{" + "x" * 600, "\udcff{garbage"]
    for line in bad:
        assert s.handle_line(line, 0.1) == []
    assert s.malformed == 7          # the last one does not start with "{" -> debug line
    assert s.state["phase"] == "READY" and s.state["counts"] == [0, 0, 0]   # good state kept


def test_debug_lines_kept_but_not_used():
    s = MachineStore("pico")
    s.handle_line("[  0.001] boot", 0.0)
    assert s.state is None and s.snapshot(0.0)["debug_lines"] == ["[  0.001] boot"]


def test_disconnected_after_3s_of_silence_and_back():
    s = MachineStore("sim")
    s.handle_line(state_msg(), 10.0)
    assert s.tick(12.9) is False and s.connected
    assert s.tick(13.1) is True and not s.connected
    assert s.state is not None       # last state still shown, but marked disconnected
    s.handle_line(state_msg(), 14.0)
    assert s.connected


def test_old_boot_id_is_dropped():
    s = MachineStore("pico")
    s.handle_line(hello(1), 0.0)
    s.handle_line(state_msg(1, counts=(2, 0, 0)), 0.1)
    s.handle_line(hello(2), 0.2)                       # Pico rebooted
    assert s.state is None                            # first state after hello replaces all
    s.handle_line(state_msg(2, counts=(0, 0, 0)), 0.3)
    s.handle_line(state_msg(1, counts=(3, 3, 3)), 0.4)  # late line from the old boot
    assert s.state["counts"] == [0, 0, 0] and s.stale == 1
    assert s.handle_line(req(5, boot=1), 0.5) == []   # old boot validation ignored
    assert s.handle_line(hello(1), 0.6) == [] and s.boot_id == 2


def test_new_boot_seen_without_hello_is_adopted():
    s = MachineStore("pico")
    s.handle_line(state_msg(9), 0.0)                  # backend started after the Pico
    assert s.boot_id == 9 and s.state is not None


def test_validation_one_at_a_time_and_duplicates():
    s = MachineStore("sim")
    s.handle_line(hello(7), 0.0)
    assert s.handle_line(req(1), 0.1) == [("validate", 1, 7)]
    assert s.handle_line(req(1), 0.2) == []           # same id while busy: duplicate
    assert s.handle_line(req(2), 0.3) == []           # busy: queued, not parallel
    assert s.queued_request == 2
    send, nxt = s.finish_validation(1, 7, "invalid", "x")
    assert send is False                              # superseded by request 2
    assert nxt == [("validate", 2, 7)]
    send, nxt = s.finish_validation(2, 7, "invalid", "cell 5 wrong")
    assert send is True and nxt == []
    assert s.handle_line(req(2), 0.4) == []           # already answered
    assert s.handle_line(req(0), 0.5) == [] and s.malformed == 1   # bad id


def test_result_dropped_if_pico_rebooted_meanwhile():
    s = MachineStore("sim")
    s.handle_line(hello(7), 0.0)
    s.handle_line(req(3), 0.1)
    s.handle_line(hello(8), 0.2)                      # reboot while validating
    send, nxt = s.finish_validation(3, 7, "valid", "")
    assert send is False and s.last_validation is None
    assert s.handle_line(req(3, boot=8), 0.3) == [("validate", 3, 8)]  # ids restart after reboot


def test_unknown_result_becomes_error():
    s = MachineStore("sim")
    s.handle_line(hello(7), 0.0)
    s.handle_line(req(1), 0.1)
    send, _ = s.finish_validation(1, 7, "maybe", "")
    assert send and s.last_validation["result"] == "error"


def test_snapshot_has_source_and_phase_text():
    s = MachineStore("sim")
    s.handle_line(state_msg(phase="MOVING", selected_column=2), 0.0)
    snap = s.snapshot(0.5)
    assert snap["source"] == "sim" and snap["phase_text"] == "Moving to Column 2"
    json.dumps(snap)                                  # must be JSON-able
