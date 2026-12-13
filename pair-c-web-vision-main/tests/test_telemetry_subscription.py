"""USB dashboard requests state; the human console and simulator do not."""
import asyncio
import queue
import unittest

from backend.pico_bridge import PicoBridge
from backend.state import MachineStore

HELLO = '{"type":"hello","proto":1,"board":"pico_w","boot_id":71,"fw":"team71-ms3-rtos"}'
STATE = ('{"type":"state","proto":1,"boot_id":71,"phase":"HOMING",'
         '"selected_column":0,"counts":[0,0,0],"total":0}')


class Port:
    def __init__(self, hello=HELLO):
        self.inbox = queue.Queue()
        self.inbox.put(hello)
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
            self.inbox.put(STATE)

    def close(self):
        pass


async def until(predicate):
    for _ in range(200):
        if predicate():
            return
        await asyncio.sleep(.01)
    raise AssertionError("timed out")


class TelemetrySubscriptionTests(unittest.IsolatedAsyncioTestCase):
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
