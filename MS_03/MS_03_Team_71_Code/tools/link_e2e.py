r"""
link_e2e.py - R3.5 end-to-end camera-link test with NO hardware.

    <pair-c>\.venv\Scripts\python.exe tools\link_e2e.py      (after building tests/host: camlink_cli)

Fake Pico  = tests/host/build/camlink_cli: the firmware's REAL pure camlink/proto code (routing, first-answer-wins,
             duplicates, stale ids, garbage, timeout), driven line by line.
Laptop     = Pair C's REAL backend code: PicoBridge + MachineStore on a fake serial port (USB channel) and
             PicoListener on a localhost TCP socket (Wi-Fi channel), both calling ONE SharedValidator around
             the EXISTING CameraValidator, exactly as `python -m backend.app --pico-listen ...` wires them.
Camera     = SIMULATED: CameraValidator's check() is replaced by a scripted function (valid / invalid / camera
             failure). This tests the LINK only. It says nothing about vision, the radio, USB CDC or a Pico.

Scenarios x channels (USB only, Wi-Fi only, both): valid, invalid, error, timeout, stale id, garbage, duplicate.
"""
import asyncio
import json
import os
import queue
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
FW = os.path.normpath(os.path.join(HERE, ".."))
PAIRC = os.path.normpath(os.path.join(FW, "..", "..", "pair-c-web-vision-main"))
CLI = os.path.join(FW, "tests", "host", "build", "camlink_cli.exe" if os.name == "nt" else "camlink_cli")
sys.path.insert(0, PAIRC)

from backend.app import CameraValidator                       # noqa: E402  (Pair C, unchanged)
from backend.pico_bridge import PicoBridge                     # noqa: E402
from backend.pico_listener import PicoListener, SharedValidator  # noqa: E402
from backend.state import MachineStore                         # noqa: E402

USB, WIFI = 1, 2
CH_NAME = {USB: "USB", WIFI: "TCP"}


class FakeSerial:
    """The bridge's transport: lines 'from the Pico' are put in rx; lines the bridge writes go to tx."""
    def __init__(self):
        self.rx, self.tx = queue.Queue(), queue.Queue()

    def read_line(self, timeout):
        try:
            return self.rx.get(timeout=timeout)
        except queue.Empty:
            return None

    def write_line(self, line):
        self.tx.put(line)

    def close(self):
        pass


class Camera:
    """SIMULATED camera for CameraValidator.check(): scripted outcome, no picture is looked at."""
    def __init__(self):
        self.next = "error"
        self.calls = 0

    def __call__(self, camera_index, warmup):
        self.calls += 1
        if self.next == "crash":
            raise RuntimeError("simulated camera failure")
        return {"result": self.next, "reason": "simulated camera (scripted)"}, None


class Cli:
    def __init__(self, proc):
        self.p = proc

    async def cmd(self, text):
        self.p.stdin.write((text + "\n").encode())
        await self.p.stdin.drain()
        out = []
        while True:
            ln = (await self.p.stdout.readline()).decode().rstrip("\r\n")
            if ln == ".":
                return out
            out.append(ln)


async def main():
    if not os.path.exists(CLI):
        print("camlink_cli not built: cmake --build tests/host/build (see docs/BUILD.md)")
        return 2
    cam = Camera()
    with tempfile.TemporaryDirectory() as logs:
        shared = SharedValidator(CameraValidator(check=cam, logs_dir=logs))
        store = MachineStore("pico")
        serial = FakeSerial()
        bridge = PicoBridge(store, lambda: serial, validator=shared, validation_deadline_s=3.0)
        shared.boot_id_source = lambda: store.boot_id
        listener = PicoListener(shared, "127.0.0.1", 0, deadline_s=3.0)
        port = await listener.start()
        btask = asyncio.ensure_future(bridge.run())
        proc = await asyncio.create_subprocess_exec(CLI, stdin=asyncio.subprocess.PIPE, stdout=asyncio.subprocess.PIPE)
        cli = Cli(proc)
        reader, writer = await asyncio.open_connection("127.0.0.1", port)

        hello = (await cli.cmd("HELLO"))[0][6:]
        serial.rx.put(hello + "\n")
        writer.write((hello + "\n").encode())
        await writer.drain()

        async def laptop_answers(lines, want):
            """Deliver the fake Pico's request lines to the laptop, collect `want` answer lines per channel."""
            got = {USB: [], WIFI: []}
            for ln in lines:
                tag, _, body = ln.partition(" ")
                if tag == "USB":
                    serial.rx.put(body + "\n")
                elif tag == "TCP":
                    writer.write((body + "\n").encode())
                    await writer.drain()
            for ch in (USB, WIFI):
                for _ in range(want.get(ch, 0)):
                    if ch == USB:
                        line = await asyncio.to_thread(serial.tx.get, True, 5.0)
                    else:
                        line = (await asyncio.wait_for(reader.readline(), 5.0)).decode().strip()
                    got[ch].append(line)
            return got

        fails, checks = 0, 0
        req = [100]
        clock = [1000]

        def check(cond, msg):
            nonlocal fails, checks
            checks += 1
            print(("PASS  " if cond else "FAIL  ") + msg)
            if not cond:
                fails += 1

        async def one(mask, outcome, label):
            req[0] += 1
            rid = req[0]
            cam.next = outcome
            lines = await cli.cmd("REQ %d %d" % (rid, mask))
            chans = [c for c in (USB, WIFI) if mask & c]
            got = await laptop_answers(lines, {c: 1 for c in chans})
            return rid, got

        modes = {"USB": USB, "Wi-Fi": WIFI, "both": USB | WIFI}
        for mname, mask in modes.items():
            for outcome, expect in (("valid", "VALID"), ("invalid", "INVALID"), ("crash", "ERROR")):
                rid, got = await one(mask, outcome, outcome)
                first = USB if mask & USB else WIFI
                res = await cli.cmd("RX %s %s" % (CH_NAME[first], got[first][0]))
                check(res and res[0].startswith("RESULT %d %s" % (rid, expect)),
                      "[%s] laptop %s -> Pico result %s (%s)" % (mname, outcome, expect, res))
                if mask == USB | WIFI:
                    dup = await cli.cmd("RX TCP %s" % got[WIFI][0])
                    check(dup == ["IGNORED"], "[both] second answer (Wi-Fi) for request %d ignored as duplicate" % rid)

            # timeout: the laptop answers, but the answer never reaches the Pico (link silent)
            rid, got = await one(mask, "valid", "timeout")
            clock[0] += 20000
            res = await cli.cmd("NOW %d" % clock[0])
            check(res and res[0].startswith("RESULT %d TIMEOUT" % rid), "[%s] no answer delivered -> TIMEOUT, never WIN (%s)" % (mname, res))
            late = await cli.cmd("RX %s %s" % (CH_NAME[USB if mask & USB else WIFI], got[USB if mask & USB else WIFI][0]))
            check(late == ["IGNORED"], "[%s] late 'valid' after the timeout ignored" % mname)

            # stale id + garbage before the real answer
            rid, got = await one(mask, "invalid", "stale")
            ch = USB if mask & USB else WIFI
            stale = json.dumps({"type": "validation_result", "request_id": rid - 1, "result": "valid"})
            r1 = await cli.cmd("RX %s %s" % (CH_NAME[ch], stale))
            r2 = await cli.cmd("RX %s %s" % (CH_NAME[ch], '{"type":"validation_result","request_id":%d,"result":"valid"' % rid))
            r3 = await cli.cmd("RX %s %s" % (CH_NAME[ch], "\x01garbage{{"))
            r4 = await cli.cmd("RX %s %s" % (CH_NAME[ch], got[ch][0]))
            check(r1 == ["IGNORED"], "[%s] stale request id ignored" % mname)
            check(r2 == ["IGNORED"] and r3 == ["IGNORED"], "[%s] garbage / truncated JSON ignored" % mname)
            check(r4 and r4[0].startswith("RESULT %d INVALID" % rid), "[%s] real answer still accepted after junk" % mname)
            r5 = await cli.cmd("RX %s %s" % (CH_NAME[ch], got[ch][0]))
            check(r5 == ["IGNORED"], "[%s] same answer again = duplicate, ignored" % mname)

        # laptop-side duplicate: the same request on both channels runs the (simulated) camera once
        calls_before = cam.calls
        rid, got = await one(USB | WIFI, "valid", "shared")
        check(cam.calls - calls_before == 1, "request on both channels -> one camera check on the laptop (%d)" % (cam.calls - calls_before))
        check(json.loads(got[USB][0])["result"] == json.loads(got[WIFI][0])["result"] == "valid", "both channels get the same answer")
        await cli.cmd("RX USB %s" % got[USB][0])

        # no channel at all -> immediate ERROR
        res = await cli.cmd("REQ 999 0")
        check(res and res[0].startswith("RESULT 999 ERROR"), "no channel -> immediate ERROR (%s)" % res)

        stats = (await cli.cmd("STATS"))[0]
        print(stats)
        print("laptop: listener answered=%d duplicates=%d stale=%d malformed=%d; store malformed=%d"
              % (listener.answered, listener.duplicates, listener.stale, listener.malformed, store.malformed))

        writer.close()
        proc.stdin.close()
        await proc.wait()
        bridge.stop()
        btask.cancel()
        await listener.stop()

    print("link_e2e: %d checks, %d failed -> %s (simulated camera; link logic only, no hardware)"
          % (checks, fails, "PASSED" if not fails else "FAILED"))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(asyncio.run(main()))
