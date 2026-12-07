"""
pico_bridge.py - the link between the Pico (or simulator) and the MachineStore.

  transport  --lines-->  PicoBridge  --> MachineStore (latest state) --> on_change() --> browsers
     ^                       |
     +--validation_result----+   (only after the validator has really looked at a camera frame)

A "transport" is any object with three BLOCKING methods:
    read_line(timeout) -> str or None     write_line(str)     close()
SerialTransport (real Pico over USB) and SimPico (fake Pico) both have them.
Blocking calls run in a worker thread (asyncio.to_thread) so the web server never freezes.

If the transport fails (USB cable pulled, COM port gone) we close it, show the problem,
and try to open it again every second. That never sends anything to the machine.

Connection messages (shown on the dashboard as "Link" and printed in the terminal, once per change):
    Opening COM5...
    Connected to COM5, waiting for hello
    Got hello from COM5, waiting for state
    Receiving data from COM5
    No data from COM5 for 3 s - ...                 (port open, but not one line arrives)
    COM5 busy - close the VS Code Serial Monitor     (another program holds the port)
    COM5 not found - is the Pico plugged in? ...
    COM5 disconnected (USB unplugged?) ...
"""

import asyncio
import json
import time

VALIDATION_DEADLINE_S = 10.0    # Pico gives up after 15 s, so we must answer well before that
REOPEN_EVERY_S = 1.0
READ_TIMEOUT_S = 0.2
NO_DATA_AFTER_S = 3.0           # port open but not one line for this long -> say so


class SerialTransport:
    """Real Pico over USB serial (pyserial). One JSON object per line."""

    def __init__(self, port, baud=115200):
        import serial                  # imported here so tests without a port still work
        self.port_name = port
        # timeout = how long readline() waits before returning what it has
        self.ser = serial.Serial(port, baud, timeout=READ_TIMEOUT_S)

    def read_line(self, timeout):
        raw = self.ser.readline()      # raises serial.SerialException if unplugged
        if not raw:
            return None
        return raw.decode("utf-8", errors="replace")

    def write_line(self, line):
        self.ser.write((line + "\n").encode("utf-8"))
        self.ser.flush()

    def close(self):
        try:
            self.ser.close()
        except Exception:
            pass


def describe_open_error(name, exc):
    """Turn the error from opening the port into a message a beginner can act on.
    On Windows pyserial reports a busy port as PermissionError / "Access is denied" and a missing
    one as FileNotFoundError, both inside a SerialException text, so we look at the text too."""
    text = str(exc)
    low = (exc.__class__.__name__ + " " + text).lower()
    if isinstance(exc, PermissionError) or "permissionerror" in low or "access is denied" in low:
        return ("%s busy - close the VS Code Serial Monitor (or any other program using %s); "
                "retrying every %.0f s" % (name, name, REOPEN_EVERY_S))
    if isinstance(exc, FileNotFoundError) or "filenotfounderror" in low or "cannot find" in low:
        return ("%s not found - is the Pico plugged in? Check the COM number with: "
                "python -m serial.tools.list_ports (retrying every %.0f s)" % (name, REOPEN_EVERY_S))
    return "cannot open %s: %s (retrying every %.0f s)" % (name, text, REOPEN_EVERY_S)


def no_vision_validator(request_id):
    """Used until Phase 4 connects the camera. It NEVER says valid: there is no picture check yet."""
    return {"result": "error", "reason": "vision not connected yet (Phase 4)"}


class PicoBridge:
    def __init__(self, store, open_transport, validator=no_vision_validator,
                 on_change=None, validation_deadline_s=VALIDATION_DEADLINE_S,
                 clock=time.monotonic, link_name="the link", log=None, no_data_after_s=NO_DATA_AFTER_S):
        """store: MachineStore.  open_transport(): returns a NEW transport (may raise).
        validator(request_id) -> {"result": "valid|invalid|error", "reason": str} (blocking).
        on_change(): called after anything visible changed (the app broadcasts the snapshot).
        link_name: used in the messages ("COM5", "simulator").  log(text): e.g. print, for the terminal."""
        self.store = store
        self.open_transport = open_transport
        self.validator = validator
        self.on_change = on_change or (lambda: None)
        self.deadline = validation_deadline_s
        self.clock = clock
        self.link_name = link_name
        self.log = log or (lambda text: None)
        self.no_data_after = no_data_after_s
        self.transport = None
        self._opened_at = None          # when the current transport was opened
        self._last_line_at = None       # when the last line (any kind) arrived on it
        self._seen_hello = False        # hello / state seen since this transport was opened
        self._seen_state = False
        self._open_failing = False      # True while opening keeps failing (retries stay quiet)
        self.sent = []                  # every line we wrote (for tests / debug)
        self._tasks = set()
        self._stop = False

    # ---------------------------------------------------------------- main loop
    async def run(self):
        while not self._stop:
            if self.transport is None:
                await self._try_open()
                if self.transport is None:
                    await self._sleep_checking(REOPEN_EVERY_S)
                    continue
            try:
                line = await asyncio.to_thread(self.transport.read_line, READ_TIMEOUT_S)
            except Exception as e:      # unplugged, port vanished, simulator closed...
                self._lost("read failed (%s)" % (e.__class__.__name__,))
                continue
            now = self.clock()
            changed = False
            if line is not None:
                self._last_line_at = now
                hello_before, state_before = self.store.hello, self.store.last_state_at
                actions = self.store.handle_line(line, now)
                if self.store.hello is not hello_before:
                    self._seen_hello = True
                if self.store.last_state_at != state_before:
                    self._seen_state = True
                for a in actions:
                    self._start_action(a)
                changed = True
            if self.store.tick(now):
                changed = True
            if self._update_link(now):
                changed = True
            if changed:
                self.on_change()

    def _set_link(self, text):
        """Show a new link message (dashboard + events + terminal). Returns True if it changed."""
        if self.store.link == text:
            return False
        self.store.link = text
        self.store._note(text)
        self.log(text)
        return True

    def _update_link(self, now):
        """While the port is open: which step are we at? Returns True if the message changed."""
        name = self.link_name
        last = self._last_line_at if self._last_line_at is not None else self._opened_at
        if last is not None and now - last > self.no_data_after:
            return self._set_link("No data from %s for %.0f s - is the Pico running Pair B's firmware, "
                                  "and is this the right COM port?" % (name, self.no_data_after))
        if self._seen_state:
            return self._set_link("Receiving data from %s" % name)
        if self._seen_hello:
            return self._set_link("Got hello from %s, waiting for state" % name)
        return self._set_link("Connected to %s, waiting for hello" % name)

    async def _sleep_checking(self, seconds):
        """Sleep, but keep the disconnect timer running so the page shows 'disconnected'."""
        end = self.clock() + seconds
        while not self._stop and self.clock() < end:
            await asyncio.sleep(0.1)
            if self.store.tick(self.clock()):
                self.on_change()

    async def _try_open(self):
        # Say "Opening..." only on the first try, not on every retry after a failure (no spam).
        if not self._open_failing:
            self._set_link("Opening %s..." % self.link_name)
        try:
            self.transport = await asyncio.to_thread(self.open_transport)
        except Exception as e:
            self.transport = None
            self._open_failing = True
            self._set_link(describe_open_error(self.link_name, e))
        else:
            self._open_failing = False
            self._opened_at = self.clock()
            self._last_line_at = None
            self._seen_hello = self._seen_state = False
            self._update_link(self._opened_at)
        self.on_change()

    def _lost(self, why):
        if self.transport is not None:
            try:
                self.transport.close()
            except Exception:
                pass
        self.transport = None
        self._opened_at = self._last_line_at = None
        self._open_failing = True          # retries stay quiet until something new happens
        self._set_link("%s disconnected (USB unplugged?): %s - retrying every %.0f s"
                       % (self.link_name, why, REOPEN_EVERY_S))
        self.on_change()

    def stop(self):
        self._stop = True
        for t in list(self._tasks):
            t.cancel()
        if self.transport is not None:
            self.transport.close()

    # ---------------------------------------------------------------- validation
    def _start_action(self, action):
        if action[0] == "validate":
            _, request_id, boot_id = action
            task = asyncio.ensure_future(self._validate(request_id, boot_id))
            self._tasks.add(task)
            task.add_done_callback(self._tasks.discard)

    async def _validate(self, request_id, boot_id):
        """Run the validator with a deadline. Any failure => "error", never "valid"."""
        try:
            out = await asyncio.wait_for(asyncio.to_thread(self.validator, request_id), self.deadline)
            result = out.get("result") if isinstance(out, dict) else None
            reason = out.get("reason", "") if isinstance(out, dict) else "validator returned no dict"
            wrong_cells = out.get("wrong_cells") if isinstance(out, dict) else None
        except asyncio.TimeoutError:
            result, reason, wrong_cells = "error", "validation took longer than %.0f s" % self.deadline, None
        except Exception as e:
            result, reason, wrong_cells = "error", "validator crashed: %s" % (e,), None
        send, next_actions = self.store.finish_validation(request_id, boot_id, result, reason,
                                                          wrong_cells)
        if send:
            line = json.dumps({"type": "validation_result", "request_id": request_id,
                               "result": self.store.last_validation["result"]},
                              separators=(",", ":"))
            await self._write(line)
        for a in next_actions:
            self._start_action(a)
        self.on_change()

    async def _write(self, line):
        if self.transport is None:
            self.store._note("could not send result: link is down")
            return
        try:
            await asyncio.to_thread(self.transport.write_line, line)
            self.sent.append(line)
        except Exception as e:
            self._lost("write failed (%s)" % (e.__class__.__name__,))
