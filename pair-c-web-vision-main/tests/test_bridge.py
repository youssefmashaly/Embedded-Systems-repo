"""Tests for backend/pico_bridge.py with fake transports (no Pico, no camera)."""
import asyncio
import json
import queue
import time

import pytest

from backend.pico_bridge import PicoBridge, no_vision_validator
from backend.sim_pico import SimPico
from backend.state import MachineStore


class FakeTransport:
    """Pretend serial port. Push lines into .incoming; can be told to 'unplug'."""

    def __init__(self, lines=()):
        self.incoming = queue.Queue()
        for l in lines:
            self.incoming.put(l)
        self.written = []
        self.unplug = False
        self.closed = False

    def read_line(self, timeout):
        if self.unplug:
            raise OSError("device disconnected")
        try:
            return self.incoming.get(timeout=timeout)
        except queue.Empty:
            return None

    def write_line(self, line):
        self.written.append(json.loads(line))

    def close(self):
        self.closed = True


def run_bridge(bridge, until, timeout=5.0):
    """Run the bridge until until() is true (or fail after timeout seconds)."""
    async def main():
        task = asyncio.ensure_future(bridge.run())
        end = time.monotonic() + timeout
        try:
            while not until():
                if time.monotonic() > end:
                    raise AssertionError("timed out waiting")
                await asyncio.sleep(0.02)
        finally:
            bridge.stop()
            task.cancel()
            try:
                await task
            except asyncio.CancelledError:
                pass
    asyncio.run(main())


HELLO = '{"type":"hello","proto":1,"boot_id":5}'
STATE = '{"type":"state","proto":1,"boot_id":5,"phase":"VALIDATING","selected_column":3,"counts":[3,3,3],"total":9,"pending_request_id":4}'
REQ4 = '{"type":"event","name":"validation_requested","boot_id":5,"request_id":4}'


def test_validation_round_trip_same_request_id():
    t = FakeTransport([HELLO, STATE, REQ4])
    store = MachineStore("pico")
    calls = []

    def validator(rid):
        calls.append(rid)
        return {"result": "invalid", "reason": "test stub"}

    b = PicoBridge(store, lambda: t, validator=validator)
    run_bridge(b, lambda: t.written)
    assert calls == [4]
    assert t.written == [{"type": "validation_result", "request_id": 4, "result": "invalid"}]


def test_default_validator_never_says_valid():
    assert no_vision_validator(1)["result"] == "error"
    t = FakeTransport([HELLO, STATE, REQ4])
    b = PicoBridge(MachineStore("pico"), lambda: t)
    run_bridge(b, lambda: t.written)
    assert t.written[0]["result"] == "error"


def test_validator_crash_and_timeout_become_error():
    def crash(rid):
        raise RuntimeError("camera exploded")

    t = FakeTransport([HELLO, STATE, REQ4])
    run_bridge(PicoBridge(MachineStore("pico"), lambda: t, validator=crash), lambda: t.written)
    assert t.written[0]["result"] == "error"

    def slow(rid):
        time.sleep(1.0)
        return {"result": "valid"}

    t2 = FakeTransport([HELLO, STATE, REQ4])
    store = MachineStore("pico")
    b = PicoBridge(store, lambda: t2, validator=slow, validation_deadline_s=0.2)
    run_bridge(b, lambda: t2.written)
    assert t2.written[0]["result"] == "error"
    assert "longer than" in store.last_validation["reason"]


def test_duplicate_request_answered_once():
    t = FakeTransport([HELLO, STATE, REQ4, REQ4])
    store = MachineStore("pico")
    b = PicoBridge(store, lambda: t, validator=lambda r: {"result": "invalid", "reason": ""})
    run_bridge(b, lambda: t.written and t.incoming.empty())
    time.sleep(0.1)
    assert len(t.written) == 1


def test_result_not_sent_after_reboot():
    t = FakeTransport([HELLO, STATE, REQ4])
    store = MachineStore("pico")

    def validator(rid):
        t.incoming.put('{"type":"hello","proto":1,"boot_id":6}')   # Pico reboots meanwhile
        time.sleep(0.3)
        return {"result": "invalid", "reason": ""}

    b = PicoBridge(store, lambda: t, validator=validator)
    run_bridge(b, lambda: store.boot_id == 6 and store.busy_request is None and not b._tasks)
    assert t.written == []


def test_survives_malformed_lines():
    t = FakeTransport(["{bad", "\x00\x01", HELLO, "{}", STATE, "x" * 2000])
    store = MachineStore("pico")
    b = PicoBridge(store, lambda: t)
    run_bridge(b, lambda: t.incoming.empty() and store.state is not None)
    time.sleep(0.05)
    assert store.malformed >= 2 and store.state["total"] == 9


def test_unplug_then_reconnect():
    first = FakeTransport([HELLO, STATE])
    second = FakeTransport(['{"type":"hello","proto":1,"boot_id":77}',
                            STATE.replace('"boot_id":5', '"boot_id":77')])
    opened = []

    def opener():
        if not opened:
            opened.append(first)
            return first
        if len(opened) == 1:
            opened.append("fail")
            raise OSError("COM5 not found")            # still unplugged
        opened.append(second)
        return second

    store = MachineStore("pico")
    b = PicoBridge(store, opener)

    async def main():
        task = asyncio.ensure_future(b.run())
        while store.state is None:
            await asyncio.sleep(0.02)
        first.unplug = True                           # pull the cable
        while "disconnected" not in store.link and "not found" not in store.link:
            await asyncio.sleep(0.02)
        assert first.closed
        end = time.monotonic() + 5
        while store.boot_id != 77:
            assert time.monotonic() < end
            await asyncio.sleep(0.05)
        b.stop()
        task.cancel()

    asyncio.run(main())
    assert store.link == "Receiving data from the link" and store.state["boot_id"] == 77


def test_disconnected_shown_when_link_is_silent():
    t = FakeTransport([HELLO, STATE])
    store = MachineStore("pico")
    fake_now = [100.0]
    b = PicoBridge(store, lambda: t, clock=lambda: fake_now[0])

    async def main():
        task = asyncio.ensure_future(b.run())
        while store.state is None:
            await asyncio.sleep(0.02)
        assert store.connected
        fake_now[0] += 3.5                            # 3.5 s of silence
        while store.connected:
            await asyncio.sleep(0.02)
        b.stop()
        task.cancel()

    asyncio.run(main())
    assert not store.connected


def test_full_game_with_simulator():
    """End to end with the simulator at 100x speed. The validator here is a TEST STUB that
    stands in for the real camera check (Phase 4). It is only used in this test."""
    sims = []

    def opener():
        sims.append(SimPico(speed=100, loop=False, seed=11))
        return sims[-1]

    store = MachineStore("sim")
    b = PicoBridge(store, opener, validator=lambda rid: {"result": "valid", "reason": "TEST STUB"})
    run_bridge(b, lambda: store.state is not None and store.state["phase"] == "WIN", timeout=10)
    assert store.last_validation["request_id"] == 1 and store.last_validation["sent"]
    assert json.loads(sims[0].received[0])["result"] == "valid"


def test_full_game_with_simulator_no_vision_ends_in_camera_error():
    store = MachineStore("sim")
    b = PicoBridge(store, lambda: SimPico(speed=100, loop=False, seed=12))
    run_bridge(b, lambda: store.state is not None and store.state["phase"] in ("CAMERA_ERROR", "WIN"),
               timeout=10)
    assert store.state["phase"] == "CAMERA_ERROR"
