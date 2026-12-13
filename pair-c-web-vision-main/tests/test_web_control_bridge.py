"""USB command contract tests. Also runnable with `python -m unittest` without web dependencies."""
import asyncio
import json
import queue
import unittest
from unittest.mock import patch

from backend.pico_bridge import PicoBridge
from backend.sim_pico import SimPico
from backend.state import MachineStore


class EchoPort:
    def __init__(self, ack=True):
        self.inbox = queue.Queue()
        self.sent = []
        self.telemetry_subscriptions = 0
        self.ack = ack
        self.inbox.put('{"type":"hello","proto":1,"board":"pico_w","boot_id":71,"fw":"team71-ms3-rtos"}')
        self.inbox.put('{"type":"state","proto":1,"boot_id":71,"phase":"IDLE","selected_column":0,"counts":[0,0,0],"total":0,"col_enabled":[true,true,true],"drop_enabled":false,"confirm_enabled":false,"start_over_enabled":false}')

    def read_line(self, timeout):
        try: return self.inbox.get(timeout=timeout)
        except queue.Empty: return None

    def write_line(self, line):
        if line == "telemetry on":
            self.telemetry_subscriptions += 1
            return
        if line == "motion status":
            self.inbox.put(" marks=0x0/0x7 nominal_match=0; motor interlocks direction=0 end_protection=0 sonar_targets=0")
            self.inbox.put("configured ABSOLUTE echoes (persisted tuning): HOME=2.30 C1=2.90 C2=9.90 C3=16.20 cm; HOME/C1 auto=BLOCKED")
            self.inbox.put("status: gates_closed=0 wifi=0 link=1 buzzer_hw=ENABLED")
            return
        msg = json.loads(line)
        self.sent.append(msg)
        if self.ack:
            self.inbox.put(json.dumps({"type": "control_ack", "boot_id": 71,
                                       "command_id": msg["command_id"], "action": msg["action"],
                                       "accepted": msg["action"] != "drop",
                                       "reason": "NOT_ALIGNED" if msg["action"] == "drop" else "NONE"}))

    def close(self): pass


async def wait_connected(store):
    for _ in range(100):
        if store.connected: return
        await asyncio.sleep(.01)
    raise AssertionError("no state")


class ControlBridgeTests(unittest.IsolatedAsyncioTestCase):
    async def test_all_six_actions_transmit_and_wait_for_ack(self):
        port = EchoPort()
        store = MachineStore("pico")
        bridge = PicoBridge(store, lambda: port)
        task = asyncio.create_task(bridge.run())
        try:
            await wait_connected(store)
            for action in ("column_1", "column_2", "column_3", "drop", "confirm", "start_over"):
                result = await bridge.control(action)
                self.assertEqual(result["action"], action)
                self.assertEqual(result["accepted"], action != "drop")
            self.assertEqual([m["action"] for m in port.sent],
                             ["column_1", "column_2", "column_3", "drop", "confirm", "start_over"])
            self.assertEqual(len({m["command_id"] for m in port.sent}), 6)
            self.assertTrue(all(m["boot_id"] == 71 for m in port.sent))
        finally:
            bridge.stop(); task.cancel()

    async def test_disconnected_and_wrong_device_never_write(self):
        port = EchoPort()
        store = MachineStore("pico")
        bridge = PicoBridge(store, lambda: port)
        self.assertFalse((await bridge.control("drop"))["accepted"])
        self.assertEqual(port.sent, [])
        task = asyncio.create_task(bridge.run())
        try:
            await wait_connected(store)
            store.hello["fw"] = "unrelated"
            self.assertFalse((await bridge.control("drop"))["accepted"])
            self.assertEqual(port.sent, [])
        finally:
            bridge.stop(); task.cancel()

    async def test_simulator_controls_are_isolated(self):
        sim = SimPico(interactive=True, speed=5, seed=1)
        store = MachineStore("sim")
        bridge = PicoBridge(store, lambda: sim)
        task = asyncio.create_task(bridge.run())
        try:
            await wait_connected(store)
            result = await bridge.control("column_3")
            self.assertTrue(result["accepted"])
            self.assertEqual(sim.s["selected_column"], 3)
            rejected = await bridge.control("drop")
            self.assertFalse(rejected["accepted"])
            self.assertEqual(sim.s["total"], 0)
        finally:
            bridge.stop(); task.cancel()

    async def test_ack_timeout_does_not_retry_drop(self):
        port = EchoPort(ack=False)
        store = MachineStore("pico")
        bridge = PicoBridge(store, lambda: port)
        task = asyncio.create_task(bridge.run())
        try:
            await wait_connected(store)
            with patch("backend.pico_bridge.CONTROL_TIMEOUT_S", .1):
                result = await bridge.control("drop")
            self.assertEqual(result["reason"], "ACK_TIMEOUT")
            self.assertEqual(len(port.sent), 1)
        finally:
            bridge.stop(); task.cancel()


class InteractiveSimulatorTests(unittest.TestCase):
    def test_nine_drops_confirm_error_and_reset(self):
        sim = SimPico(interactive=True, speed=1, seed=3)
        command_id = 0

        def send(action):
            nonlocal command_id
            command_id += 1
            sim._handle_input(json.dumps({"type": "control", "boot_id": sim.boot_id,
                                          "command_id": command_id, "action": action}))
            return json.loads(sim.outbox[-1])

        def advance():
            sim.transition_at = 0
            sim._poll()

        for col in (3, 1, 2):
            self.assertTrue(send("column_%d" % col)["accepted"])
            advance()
            self.assertEqual(sim.s["phase"], "READY")
            for _ in range(3):
                self.assertTrue(send("drop")["accepted"])
                self.assertFalse(send("drop")["accepted"])
                for _ in range(3): advance()
        self.assertEqual(sim.s["counts"], [3, 3, 3])
        self.assertEqual(sim.s["total"], 9)
        self.assertTrue(send("confirm")["accepted"])
        rid = sim.s["pending_request_id"]
        sim._handle_input(json.dumps({"type": "validation_result", "request_id": rid, "result": "error"}))
        sim._poll()
        self.assertEqual(sim.s["phase"], "CAMERA_ERROR")
        self.assertTrue(send("start_over")["accepted"])
        for _ in range(3): advance()
        self.assertEqual(sim.s["counts"], [0, 0, 0])


if __name__ == "__main__": unittest.main()
