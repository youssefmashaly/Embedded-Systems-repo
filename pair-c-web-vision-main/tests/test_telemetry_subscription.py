"""USB dashboard requests state; the human console and simulator do not."""
import asyncio
import json
from pathlib import Path
import queue
import sys
import types
import unittest

from backend.pico_bridge import PicoBridge, SerialTransport
from backend.state import MachineStore
from backend.state import MAX_LINE_BYTES

HELLO = '{"type":"hello","proto":1,"board":"pico_w","boot_id":71,"fw":"team71-ms3-rtos"}'
STATE = ('{"type":"state","proto":1,"boot_id":71,"phase":"HOMING",'
         '"selected_column":0,"counts":[0,0,0],"total":0}')


def full_firmware_state():
    """A complete current firmware-shaped frame, including the fields that grew past 2 KB."""
    state = json.loads(STATE)
    state.update(t_ms=4294967295, col_enabled=[False] * 3, drop_enabled=False,
                 confirm_enabled=False, start_over_enabled=False,
                 drop_gate_open=False, reset_gate_open=False, pending_request_id=None,
                 blocked=None, message=None, error=None)
    state["motion"] = dict.fromkeys((
        "moving aligned fault position_estimated home_estimated sonar_valid gp18_high "
        "bench_armed bench_running").split(), False)
    state["motion"].update(dict.fromkeys((
        "fault_bits sonar_age_ms sonar_sign selected_column direction pwm_pct bench_dir "
        "bench_level bench_completed_level bench_last_result bench_result_seq bench_guard_bits").split(), 0))
    state["motion"].update({k: 9.90 for k in (
        "distance_cm", "target_cm", "tolerance_cm", "sonar_raw_cm", "sonar_filtered_cm",
        "home_distance_cm", "error_cm")})
    state["auto_rail"] = {"phase": "REFUSED", "column": 0, "sequence_step": 0,
        "sequence_kind": 0, "subsystem_mode": False, "left_only": True,
        "target_cm": 9.9, "tolerance_cm": .5, "error_cm": 0, "stable": 0,
        "result_seq": 1, "reason": "PHYSICAL_CUTOFF_AND_HOME_BOUNDARY_UNVERIFIED",
        "limit_mode": "SINGLE_FAR_LIMIT", "home_witnessed": False, "home_ref_cm": 2.3,
        "stop_echo_cm": 9.9, "post_stop_change_cm": 0, "home_limit_installed": False,
        "gp20_high": None, "direction_verified": False, "end_verified": False,
        "targets_verified": False, "near_verified": False, "coast_verified": False,
        "planned_travel_cm": 7.6, "planned_cruise_ms": 5649,
        "planned_approach_ms": 0, "planned_ramp_ms": 175,
        "planned_motor_on_ms": 10280, "watchdog_ms": 15000,
        "approach_profile_used": False}
    state["auto_drop"] = {"running": False, "column": 0, "phase": "IDLE",
        "seq": 0, "ok": False, "reason": "NONE"}
    state["manual_jog"] = {"phase": "IDLE", "dir_level": -1,
        "requested_pwm_pct": 0, "actual_pwm_pct": 0, "start_cm": 0,
        "end_cm": 0, "delta_cm": 0.0, "result_seq": 0, "reason": "IDLE"}
    state["manual_demo"] = {"active": False, "selected_column": 0,
        "aligned": False, "stable": 0, "drop_running": False,
        "counts": [3, 3, 3], "seq": 0, "last_ok": False, "last_reason": "NONE"}
    state["manual_demo_detail"] = {"witness": "SENSOR_UNSTABLE",
        "drop_phase": "CLOSING", "target_cm": 16.2, "band_min_cm": 16,
        "band_max_cm": 16.3, "error_cm": 0}
    state["reset_test"] = {"ready": True, "verified": True,
        "positional_verified": True, "down_travel_verified": True,
        "calibration_active": False, "calibration_seq": 0, "phase": "COMPLETED",
        "pwm_active": False, "pulse_us": 0, "closed_us": 1150,
        "requested_open_us": 500, "hold_ms": 5000, "seq": 1,
        "last_ok": True, "last_reason": "COMPLETED_COMMANDED_RETURN_POSITION_UNMEASURED"}
    line = json.dumps(state, separators=(",", ":"))
    assert 2048 < len(line.encode()) < MAX_LINE_BYTES
    return line


def test_firmware_json_state_never_formats_a_leading_plus_number():
    firmware = (Path(__file__).resolve().parents[2] / "MS_03" /
                "MS_03_Team_71_Code" / "src" / "tasks" / "task_diag.c")
    source = firmware.read_text(encoding="utf-8")
    state_writer = source.split("static void print_state_json", 1)[1].split("static void print_log", 1)[0]
    assert '%+' not in state_writer


def test_usb_serial_reassembles_a_state_split_by_read_timeouts(monkeypatch):
    full = full_firmware_state().encode() + b"\n"
    chunks = [HELLO.encode() + b"\n", full[:850], full[850:1700], full[1700:]]

    class FakeSerial:
        def __init__(self, *args, **kwargs):
            self.chunks = chunks

        def readline(self):
            return self.chunks.pop(0) if self.chunks else b""

        def close(self):
            pass

    monkeypatch.setitem(sys.modules, "serial", types.SimpleNamespace(Serial=FakeSerial))
    link = SerialTransport("COM6")
    assert link.read_line(.2) == HELLO + "\n"
    assert link.read_line(.2) is None
    assert link.read_line(.2) is None
    state = link.read_line(.2)
    assert state == full.decode()
    store = MachineStore("pico")
    store.handle_line(HELLO, 0.0)
    store.handle_line(state, 0.1)
    assert store.connected and store.state["manual_jog"]["delta_cm"] == 0.0


class Port:
    def __init__(self, hello=HELLO, state=STATE):
        self.inbox = queue.Queue()
        self.inbox.put(hello)
        self.state = state
        self.writes = []
        self.unplug = False

    def read_line(self, timeout):
        if self.unplug:
            raise OSError("unplugged")
        try:
            return self.inbox.get(timeout=timeout)
        except queue.Empty:
            return None

    def write_line(self, line):
        self.writes.append(line)
        if line == "telemetry on":
            self.inbox.put(self.state)

    def close(self):
        pass


async def until(predicate):
    for _ in range(200):
        if predicate():
            return
        await asyncio.sleep(.01)
    raise AssertionError("timed out")


class TelemetrySubscriptionTests(unittest.IsolatedAsyncioTestCase):
    async def test_hello_invalid_plus_delta_then_full_state_recovers_live_usb(self):
        good = full_firmware_state()
        bad = good.replace('"delta_cm":0.0', '"delta_cm":+0.0')
        self.assertNotEqual(bad, good)
        port = Port(state=bad)
        store = MachineStore("pico")
        bridge = PicoBridge(store, lambda: port, subscribe_telemetry=True)
        task = asyncio.create_task(bridge.run())
        try:
            await until(lambda: port.writes and store.malformed > 0)
            self.assertIn("waiting for state", store.link)
            self.assertFalse(store.connected)
            port.inbox.put(good)
            await until(lambda: store.control_ready)
            self.assertEqual(store.state["manual_jog"]["delta_cm"], 0.0)
            await until(lambda: "Receiving data" in store.link)
            self.assertIn("Receiving data", store.link)
        finally:
            bridge.stop()
            task.cancel()

    async def test_real_link_subscribes_renews_and_resubscribes_after_reconnect(self):
        ports = [Port(), Port()]
        opened = []
        fake_now = [100.0]

        def opener():
            opened.append(1)
            return ports[min(len(opened) - 1, 1)]

        bridge = PicoBridge(MachineStore("pico"), opener, clock=lambda: fake_now[0],
                            subscribe_telemetry=True)
        task = asyncio.create_task(bridge.run())
        try:
            await until(lambda: bridge.store.connected and ports[0].writes)
            self.assertEqual(ports[0].writes[0], "telemetry on")
            await until(lambda: "motion status" in ports[0].writes)
            self.assertEqual(bridge.sent, [])  # lease renewals do not fill command history
            fake_now[0] += 2.1
            await until(lambda: ports[0].writes.count("telemetry on") == 2)
            ports[0].unplug = True
            await until(lambda: len(opened) == 2 and ports[1].writes)
            self.assertEqual(ports[1].writes[0], "telemetry on")
        finally:
            bridge.stop()
            task.cancel()

    async def test_wrong_device_receives_no_subscription(self):
        port = Port('{"type":"hello","proto":1,"board":"other","boot_id":71,"fw":"other"}')
        bridge = PicoBridge(MachineStore("pico"), lambda: port, subscribe_telemetry=True)
        task = asyncio.create_task(bridge.run())
        try:
            await asyncio.sleep(.3)
            self.assertEqual(port.writes, [])
        finally:
            bridge.stop()
            task.cancel()
