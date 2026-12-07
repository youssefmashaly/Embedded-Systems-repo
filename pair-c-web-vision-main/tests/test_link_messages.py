"""Phase 5 prep: the connection messages for the real Pico link (no Pico needed, fake transports)."""
import asyncio
import time

import pytest

from backend.pico_bridge import PicoBridge, describe_open_error
from backend.state import MachineStore
from tests.test_bridge import HELLO, STATE, FakeTransport


def wait_for(bridge, until, timeout=5.0):
    """Run the bridge until until() is true (the bridge is stopped afterwards)."""
    async def main():
        task = asyncio.ensure_future(bridge.run())
        end = time.monotonic() + timeout
        try:
            while not until():
                assert time.monotonic() < end, "timed out, link = %r" % bridge.store.link
                await asyncio.sleep(0.02)
        finally:
            bridge.stop()
            task.cancel()
            try:
                await task
            except asyncio.CancelledError:
                pass
    asyncio.run(main())


# --- what pyserial really raises on Windows (text copied from its error format) ---------------
class SerialException(OSError):      # stands in for serial.SerialException (a subclass of OSError)
    pass


BUSY = SerialException("could not open port 'COM5': PermissionError(13, 'Access is denied.', None, 5)")
MISSING = SerialException("could not open port 'COM9': FileNotFoundError(2, 'The system cannot find "
                          "the file specified.', None, 2)")


def test_busy_port_says_close_serial_monitor():
    msg = describe_open_error("COM5", BUSY)
    assert msg.startswith("COM5 busy") and "Serial Monitor" in msg


def test_missing_port_says_plug_in_and_list_ports():
    msg = describe_open_error("COM9", MISSING)
    assert msg.startswith("COM9 not found") and "serial.tools.list_ports" in msg


def test_other_open_error_keeps_the_text():
    assert "weird" in describe_open_error("COM5", OSError("weird"))


def test_steps_opening_hello_state_receiving():
    t = FakeTransport()
    logged = []
    b = PicoBridge(MachineStore("pico"), lambda: t, link_name="COM5", log=logged.append)

    async def main():
        task = asyncio.ensure_future(b.run())
        for line, expected in [(None, "Connected to COM5, waiting for hello"),
                               (HELLO, "Got hello from COM5, waiting for state"),
                               (STATE, "Receiving data from COM5")]:
            if line:
                t.incoming.put(line)
            end = time.monotonic() + 5
            while not (logged and logged[-1] == expected):
                assert time.monotonic() < end, logged
                await asyncio.sleep(0.02)
        b.stop()
        task.cancel()

    asyncio.run(main())
    assert logged == ["Opening COM5...", "Connected to COM5, waiting for hello",
                      "Got hello from COM5, waiting for state", "Receiving data from COM5"]


def test_state_without_hello_also_counts_as_receiving():
    """Backend started after the Pico: no hello comes, but state does."""
    t = FakeTransport([STATE])
    b = PicoBridge(MachineStore("pico"), lambda: t, link_name="COM5")
    wait_for(b, lambda: b.store.link == "Receiving data from COM5")


def test_no_data_for_3_s_is_reported_and_clears_when_data_comes():
    t = FakeTransport()
    fake_now = [100.0]
    b = PicoBridge(MachineStore("pico"), lambda: t, link_name="COM5", clock=lambda: fake_now[0])

    async def main():
        task = asyncio.ensure_future(b.run())
        while not b.store.link.startswith("Connected"):
            await asyncio.sleep(0.02)
        fake_now[0] += 3.5                                  # 3.5 s without a single line
        while not b.store.link.startswith("No data from COM5 for 3 s"):
            await asyncio.sleep(0.02)
        t.incoming.put(STATE)                               # data again
        while b.store.link != "Receiving data from COM5":
            await asyncio.sleep(0.02)
        b.stop()
        task.cancel()

    asyncio.run(main())


def test_busy_port_message_is_printed_once_not_every_retry():
    tries = []

    def opener():
        tries.append(1)
        raise BUSY

    logged = []
    b = PicoBridge(MachineStore("pico"), opener, link_name="COM5", log=logged.append)
    wait_for(b, lambda: len(tries) >= 3, timeout=6)       # retries every 1 s
    assert logged[0] == "Opening COM5..."
    assert logged[1].startswith("COM5 busy")
    assert len(logged) == 2                               # no repeat on every retry


def test_unplug_says_disconnected_then_reconnects():
    first = FakeTransport([HELLO, STATE])
    second = FakeTransport([STATE])
    opened = []

    def opener():
        opened.append(1)
        return first if len(opened) == 1 else second

    logged = []
    b = PicoBridge(MachineStore("pico"), opener, link_name="COM5", log=logged.append)

    async def main():
        task = asyncio.ensure_future(b.run())
        end = time.monotonic() + 5
        while b.store.link != "Receiving data from COM5":
            assert time.monotonic() < end
            await asyncio.sleep(0.02)
        first.unplug = True                                 # pull the USB cable
        while len(opened) < 2 or b.store.link != "Receiving data from COM5":
            assert time.monotonic() < end, logged
            await asyncio.sleep(0.02)
        b.stop()
        task.cancel()

    asyncio.run(main())
    assert first.closed
    gone = [m for m in logged if m.startswith("COM5 disconnected (USB unplugged?)")]
    assert len(gone) == 1
    # after the unplug: disconnected -> connected again -> receiving (no extra "Opening" spam)
    assert logged[logged.index(gone[0]):] == [gone[0], "Connected to COM5, waiting for hello",
                                              "Receiving data from COM5"]


@pytest.mark.parametrize("source,name", [("sim", "simulator")])
def test_app_passes_simulator_name(source, name):
    from backend.app import create_app
    from backend.sim_pico import SimPico
    app = create_app(lambda: SimPico(speed=100), source=source, access_code="x")
    assert app.state.bridge.link_name == name
