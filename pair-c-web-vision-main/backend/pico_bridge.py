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
import math
import re
import socket
import time
from .state import MAX_LINE_BYTES

CONTROL_TIMEOUT_S = 2.0
CONTROL_ACTIONS = ("column_1", "column_2", "column_3", "drop", "confirm", "start_over")

VALIDATION_DEADLINE_S = 10.0    # Pico gives up after 15 s, so we must answer well before that
REOPEN_EVERY_S = 1.0
READ_TIMEOUT_S = 0.2
NO_DATA_AFTER_S = 3.0           # port open but not one line for this long -> say so
TELEMETRY_RENEW_S = 2.0          # firmware lease is 5 s; renewal never moves hardware
HARDWARE_TEST_COMMANDS = {"buzzer": "buzz test", "drop": "dservo test", "reset_status": "rservo status",
                          "motor_status": "motor bench status", "motor_arm": "motor bench arm unloaded",
                          "motor_a": "motor bench a", "motor_b": "motor bench b", "motor_stop": "motor bench stop",
                          "demo_on": "demo on", "demo_off": "demo off", "demo_select_1": "demo column 1", "demo_select_2": "demo column 2",
                          "demo_select_3": "demo column 3", "demo_drop": "demo drop", "demo_status": "demo status",
                          "reset_test": "rservo demo start", "reset_stop": "rservo demo stop",
                          "reset_cal_start": "rservo cal start 1150", "reset_step_down": "rservo step -50",
                          "reset_step_up": "rservo step +50"}
HARDWARE_TEST_COMMANDS.update({"rail_arm": "rail arm", "rail_c1": "rail c1",
                               "rail_c2": "rail c2", "rail_c3": "rail c3",
                               "rail_sequence": "rail sequence", "rail_stop": "rail stop",
                               "rail_reference": "rail reference", "rail_manual_home": "rail manualhome",
                               "rail_manual_c1": "rail manualc1", "rail_manual_c2": "rail manualc2",
                               "rail_manual_c3": "rail manualc3",
                               "rail_home": "rail home", "rail_reverse_c2": "rail reversec2 confirmed",
                               "rail_full": "rail full", "rail_retreat": "rail seek"})
HARDWARE_TEST_COMMANDS.update({"rail_cal_approach": "rail calapproach",
                               "rail_cal_cruise": "rail calcruise",
                               "rail_calibrate": "rail calibrate", "rail_cal_save": "rail calsave"})
HARDWARE_TEST_COMMANDS.update({"sub_arm": "sub arm", "sub_c1": "sub c1",
                               "sub_c2": "sub c2", "sub_c3": "sub c3",
                               "sub_sequence": "sub sequence", "sub_full": "sub full",
                               "sub_stop": "sub stop"})
# Player game (PLAY tab). The Pico owns the per-column counts and the 9/9 -> 5 s -> HOME run.
HARDWARE_TEST_COMMANDS.update({"rail_game_start": "rail gamestart", "rail_game_drop": "rail gamedrop",
                               "rail_game_end": "rail gameend", "buzz_win": "buzz win",
                               "buzz_lose": "buzz lose"})
# The one player phone may send only these (game moves reuse the timed column runs).
PLAYER_ACTIONS = ("rail_game_start", "rail_c1", "rail_c2", "rail_c3", "rail_game_drop", "rail_stop")
# Player PLAY refused because the Pico has no fresh confirmed position: the operator must check HOME.
PLAYER_WAIT_FOR_OPERATOR = ("ASK_THE_OPERATOR_TO_CONFIRM_HOME", "GAME_START_REQUIRES_CONFIRMED_POSITION_USE_ADMIN")
GAME_SEQ_ACTIONS = {"rail_game_start": ("GAME_STARTED",), "rail_game_drop": ("GAME_DROP_STARTED",),
                    "rail_game_end": ("GAME_ENDED",)}
RAIL_BUSY_PHASES = ("DEADTIME", "MOVING", "APPROACHING", "STOPPING", "VERIFY", "SENSOR_PAUSE", "PAUSE",
                    "DROP_WAIT", "TIMED_DEADTIME", "TIMED_MOVING", "HOME_CHECK")
HARDWARE_TEST_COOLDOWN_S = {"buzzer": 2.0, "buzz_win": 2.0, "buzz_lose": 2.0,
                            "rail_game_start": 1.0, "rail_game_drop": 1.0, "rail_game_end": 0.0, "drop": 10.0, "reset_status": 1.0,
                            "motor_status": 0.5, "motor_arm": 1.0, "motor_a": 1.0,
                            "motor_b": 1.0, "motor_stop": 0.0,
                            "demo_on": 2.0, "demo_off": 0.0, "demo_select_1": 0.5, "demo_select_2": 0.5,
                            "demo_select_3": 0.5, "demo_drop": 7.0, "demo_status": 0.5,
                            "reset_test": 20.0, "reset_stop": 0.0,
                            "reset_cal_start": 2.0, "reset_step_down": 0.55, "reset_step_up": 0.55}
HARDWARE_TEST_COOLDOWN_S.update({"rail_arm": 1.0, "rail_c1": 1.0, "rail_c2": 1.0,
                                 "rail_c3": 1.0, "rail_sequence": 1.0, "rail_stop": 0.0,
                                 "rail_reference": 1.0, "rail_manual_home": 1.0,
                                 "rail_manual_c1": 1.0, "rail_manual_c2": 1.0,
                                 "rail_manual_c3": 1.0, "rail_home": 1.0, "rail_reverse_c2": 1.0,
                                 "rail_full": 1.0, "rail_retreat": 1.0})
HARDWARE_TEST_COOLDOWN_S.update({"rail_cal_approach": 1.0, "rail_cal_cruise": 1.0,
                                 "rail_calibrate": 1.0, "rail_cal_save": 2.0})
HARDWARE_TEST_COOLDOWN_S.update({a: (0.0 if a == "sub_stop" else 1.0)
                                 for a in HARDWARE_TEST_COMMANDS if a.startswith("sub_")})
DEMO_CMD_IDS = {"demo_on": 108, "demo_off": 109, "demo_select_1": 110, "demo_select_2": 110,
                "demo_select_3": 110, "demo_drop": 111, "demo_status": 112}
RESET_TEST_CMD_IDS = {"reset_test": 113, "reset_stop": 114}
RESET_CAL_CMD_IDS = {"reset_cal_start": 101, "reset_step_down": 102, "reset_step_up": 102}
MOTOR_BENCH_SETTINGS = {1: (10, 150), 2: (20, 250), 3: (30, 300)}


def hardware_result_deadline_s(action):
    """Backend must wait longer than the bounded Pico motion plus settling."""
    if action == "sub_full": return 130.0
    if action == "sub_sequence": return 90.0
    if action in ("sub_c1", "sub_c2", "sub_c3"): return 30.0
    if action == "rail_full": return 70.0
    if action == "rail_sequence": return 40.0
    # Any column-to-column timed run may touch C3: up to 32 s PWM-on (34 s wall).
    if action in ("rail_c1", "rail_c2", "rail_c3", "rail_home"): return 36.0
    if action == "rail_reverse_c2": return 20.0
    # LEFT RETREAT: up to 38 s LEFT until GP18 (40 s wall); the reply is the GP18 hit.
    if action == "rail_retreat": return 42.0
    if action == "reset_test": return 30.0
    return 12.0


class SerialTransport:
    """Real Pico over USB serial (pyserial). One JSON object per line."""

    def __init__(self, port, baud=115200):
        import serial                  # imported here so tests without a port still work
        self.port_name = port
        # timeout = how long readline() waits before returning what it has
        self.ser = serial.Serial(port, baud, timeout=READ_TIMEOUT_S, write_timeout=1.0)
        self.pending = bytearray()
        self.discarding_oversize = False

    def read_line(self, timeout):
        raw = self.ser.readline()      # raises serial.SerialException if unplugged
        if not raw:
            return None
        if self.discarding_oversize:
            if b"\n" in raw:
                self.discarding_oversize = False
            return None
        self.pending.extend(raw)
        if len(self.pending) > MAX_LINE_BYTES + 1:
            self.pending.clear()
            self.discarding_oversize = b"\n" not in raw
            return "{oversize USB line"  # counted as malformed; never use a fragment as state
        if b"\n" not in self.pending:
            return None  # pyserial timed out mid-frame; keep the bytes for the next read
        line = bytes(self.pending)
        self.pending.clear()
        return line.decode("utf-8", errors="replace")

    def write_line(self, line):
        self.ser.write((line + "\n").encode("utf-8"))
        self.ser.flush()

    def close(self):
        try:
            self.ser.close()
        except Exception:
            pass


class WifiSocketTransport:
    """One Pico-originated TCP session using the USB bridge's line protocol."""

    is_wifi = True

    def __init__(self, sock, peer):
        self.sock, self.peer = sock, peer
        self.pending = bytearray()

    def read_line(self, timeout):
        self.sock.settimeout(timeout)
        while True:
            end = self.pending.find(b"\n")
            if end >= 0:
                raw = bytes(self.pending[:end + 1])
                del self.pending[:end + 1]
                return raw.decode("utf-8", errors="replace")
            try:
                data = self.sock.recv(512)
            except socket.timeout:
                return None
            if not data:
                raise ConnectionError("Pico TCP session closed")
            self.pending.extend(data)
            if len(self.pending) > MAX_LINE_BYTES and b"\n" not in self.pending:
                raise ValueError("oversize Pico TCP line")

    def write_line(self, line):
        self.sock.sendall((line + "\n").encode("utf-8"))

    def close(self):
        try:
            self.sock.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass
        self.sock.close()


class WifiInboundServer:
    """The Pico dials the configured laptop IP; one TCP session owns control."""

    def __init__(self, host="0.0.0.0", port=5005):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind((host, port))
        self.sock.listen(1)
        self.port = self.sock.getsockname()[1]

    def accept(self):
        self.sock.settimeout(1.0)
        connection, peer = self.sock.accept()
        return WifiSocketTransport(connection, peer)

    def close(self):
        self.sock.close()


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
                 clock=time.monotonic, link_name="the link", log=None, no_data_after_s=NO_DATA_AFTER_S,
                 subscribe_telemetry=False):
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
        self.subscribe_telemetry = subscribe_telemetry  # only the real Pico USB backend enables this
        self._telemetry_last_sent = None
        self.transport = None
        self._opened_at = None          # when the current transport was opened
        self._last_line_at = None       # when the last line (any kind) arrived on it
        self._seen_hello = False        # hello / state seen since this transport was opened
        self._seen_state = False
        self._open_failing = False      # True while opening keeps failing (retries stay quiet)
        self.sent = []                  # every line we wrote (for tests / debug)
        self._tasks = set()
        self._stop = False
        self._control_pending = None
        self._control_lock = asyncio.Lock()
        self._write_lock = asyncio.Lock()
        self._jog_lock = asyncio.Lock()
        self._jog_hold_id = None
        self._jog_cancelled = set()
        self._jog_last_send = 0.0
        self._jog_action = None
        self._jog_duty = 0
        self._last_command_id = 0
        self._hardware_pending = None
        self._hardware_last = {}
        self._safety_last_sent = None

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
                self._receive_control_ack(line)
                self._receive_hardware_line(line)
                hello_before, state_before = self.store.hello, self.store.last_state_at
                actions = self.store.handle_line(line, now)
                self._receive_rail_state()
                if self._hardware_pending is not None and self._hardware_pending["boot_id"] != self.store.boot_id:
                    self._finish_hardware(False, "PICO_REBOOTED", "Pico boot ID changed", "unconfirmed")
                if self._control_pending is not None and self.store.boot_id != self._control_pending[0]:
                    pending = self._control_pending
                    if not pending[3].done(): pending[3].set_result({"accepted": False, "reason": "PICO_REBOOTED"})
                if self.store.hello is not hello_before:
                    self._seen_hello = True
                if self.store.last_state_at != state_before:
                    self._seen_state = True
                for a in actions:
                    self._start_action(a)
                changed = True
            hello = self.store.hello or {}
            if (self.subscribe_telemetry and self.transport is not None and self._seen_hello
                    and hello.get("board") == "pico_w"
                    and str(hello.get("fw", "")).startswith("team71")
                    and (self._telemetry_last_sent is None or
                         now - self._telemetry_last_sent >= TELEMETRY_RENEW_S)):
                await self._write("telemetry on", record=False)
                self._telemetry_last_sent = now
            if (self.transport is not None and getattr(self.transport, "is_wifi", False) and
                    self._last_line_at is not None and now - self._last_line_at > 6.0):
                self._lost("no Wi-Fi telemetry for 6 s")
                continue
            if self.store.tick(now):
                changed = True
            if (self._hardware_pending is not None and self._hardware_pending["future"].done() and
                    now - self._hardware_pending["sent_at"] >
                    hardware_result_deadline_s(self._hardware_pending["action"])):
                if self._hardware_pending["action"] == "reset_test":
                    # A missing terminal reply must not leave a supervised GP14 cycle running.
                    await self._write("rservo demo stop", record=False)
                if self._hardware_pending["action"].startswith(("rail_", "sub_")):
                    rail = ((self.store.state or {}).get("auto_rail") or {})
                    moving = rail.get("phase") in ("DEADTIME", "MOVING", "APPROACHING",
                                                    "SENSOR_PAUSE", "STOPPING", "VERIFY", "PAUSE", "DROP_WAIT")
                    stop_line = "sub stop" if self._hardware_pending["action"].startswith("sub_") else "rail stop"
                    self._finish_hardware(False, "BACKEND_RESULT_TIMEOUT_STOP_REQUESTED" if moving else
                                          "PICO_TERMINAL_RESULT_NOT_CORRELATED",
                                          "Backend result deadline; stop sent only if Pico state still active",
                                          "unconfirmed")
                    if moving:
                        await self._write(stop_line, record=False)
                else:
                    self._finish_hardware(False, "CYCLE_TIMEOUT", "No completed cycle reply from Pico", "unconfirmed")
            control_ready = (self.transport is not None and self._seen_hello and self._seen_state
                             and self.store.connected and self.store.state is not None and
                             (self.store.source == "sim" or
                              (hello.get("board") == "pico_w" and
                               str(hello.get("fw", "")).startswith("team71"))))
            if self.store.control_ready != control_ready:
                self.store.control_ready = control_ready
                changed = True
            if (self.store.source == "pico" and self.subscribe_telemetry and control_ready and
                    self._hardware_pending is None and self._control_pending is None and
                    (self._safety_last_sent is None or now - self._safety_last_sent >= 10.0)):
                await self._write("motion status", record=False)  # read-only Pico diagnostics
                self._safety_last_sent = now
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
        name = self.link_name + (" (Pico %s)" % self.store.pico_ip if self.store.pico_ip else "")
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
            self.store.pico_ip = self.transport.peer[0] if getattr(self.transport, "is_wifi", False) else None
            self._opened_at = self.clock()
            self._last_line_at = None
            self._seen_hello = self._seen_state = False
            self._telemetry_last_sent = None
            self._safety_last_sent = None
            self._update_link(self._opened_at)
        self.on_change()

    def _lost(self, why):
        was_wifi = self.transport is not None and getattr(self.transport, "is_wifi", False)
        if self._jog_hold_id:
            self._jog_cancelled.add(self._jog_hold_id)
        self._jog_hold_id = None
        self._finish_hardware(False, "DISCONNECTED", "Pico link lost", "refused")
        if self._control_pending is not None:
            pending = self._control_pending
            if not pending[3].done():
                pending[3].set_result({"accepted": False, "reason": "DISCONNECTED"})
        was_wifi = getattr(self.transport, "is_wifi", False)   # read before the transport is cleared
        if self.transport is not None:
            try:
                self.transport.close()
            except Exception:
                pass
        self.transport = None
        self._opened_at = self._last_line_at = None
        self._seen_hello = self._seen_state = False
        self._telemetry_last_sent = None
        self._safety_last_sent = None
        self.store.connected = False
        self.store.pico_ip = None
        self.store.control_ready = False
        self._open_failing = True          # retries stay quiet until something new happens
        # USB keeps the beginner hint (README table); a Wi-Fi session has no cable to check.
        self._set_link("%s disconnected%s: %s - retrying every %.0f s"
                       % (self.link_name, "" if was_wifi else " (USB unplugged?)", why, REOPEN_EVERY_S))
        self.on_change()

    def stop(self):
        self._stop = True
        self._finish_hardware(False, "DISCONNECTED", "USB link closed", "refused")
        if self._control_pending is not None and not self._control_pending[3].done():
            self._control_pending[3].set_result({"accepted": False, "reason": "DISCONNECTED"})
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

    async def _write(self, line, record=True):
        if self.transport is None:
            self.store._note("could not send result: link is down")
            return
        try:
            async with self._write_lock:
                if self.transport is None:
                    raise ConnectionError("link closed before write")
                await asyncio.to_thread(self.transport.write_line, line)
                if record:
                    self.sent.append(line)
        except Exception as e:
            self._lost("write failed (%s)" % (e.__class__.__name__,))

    async def manual_jog(self, action, hold_id=None, duty=0, confirmed=False):
        """Fixed allowlist. A write is only SENT; Pico manual_jog telemetry confirms output."""
        if action not in ("start_a", "start_b", "renew", "release", "stop"):
            return {"accepted": False, "status": "refused", "reason": "INVALID_JOG_ACTION"}
        async with self._jog_lock:
            if action in ("release", "stop"):
                if hold_id:
                    self._jog_cancelled.add(hold_id)
                self._jog_hold_id = None
                if self.transport is None:
                    return {"accepted": False, "status": "refused", "reason": "REAL_PICO_DISCONNECTED_LEASE_WILL_EXPIRE"}
                await self._write("jog release" if action == "release" else "jog stop", record=False)
                if self.transport is None:
                    return {"accepted": False, "status": "refused", "reason": "STOP_WRITE_FAILED_LEASE_WILL_EXPIRE"}
                return {"accepted": False, "status": "sent", "reason":
                        "RELEASE_SENT_AWAIT_PICO_PWM_ZERO" if action == "release" else
                        "STOP_SENT_AWAIT_PICO_PWM_ZERO"}
            if self.transport is None or not self._seen_hello or not self._seen_state:
                return {"accepted": False, "status": "refused", "reason": "REAL_PICO_DISCONNECTED"}
            if not hold_id or hold_id in self._jog_cancelled:
                return {"accepted": False, "status": "refused", "reason": "HOLD_CANCELLED_OR_MISSING"}
            if action.startswith("start_"):
                if self._jog_hold_id is not None:
                    return {"accepted": False, "status": "refused", "reason": "JOG_ALREADY_ACTIVE"}
                if confirmed is not True:
                    return {"accepted": False, "status": "refused", "reason": "CUTOFF_AND_C2_POSITION_CONFIRMATION_REQUIRED"}
                if type(duty) is not int or duty not in (20, 25, 30, 35, 40):
                    return {"accepted": False, "status": "refused", "reason": "DUTY_MUST_BE_20_TO_40_IN_STEPS_OF_5"}
                state = self.store.state or {}
                motion = state.get("motion") or {}
                cm = motion.get("sonar_filtered_cm")
                if (motion.get("moving") is not False or motion.get("pwm_pct") != 0 or
                        motion.get("fault") is not False or motion.get("gp18_high") is not False or
                        motion.get("sonar_valid") is not True or not isinstance(cm, (float, int)) or
                        not 7.0 <= cm <= 12.0 or (state.get("manual_demo") or {}).get("active") or
                        (state.get("reset_test") or {}).get("phase") in
                        ("STARTED", "OPENING", "OPEN", "HOLDING", "CLOSING")):
                    return {"accepted": False, "status": "refused", "reason": "JOG_REQUIRES_STOPPED_C2_INTERIOR_HEALTHY_SONAR_GP18_LOW"}
                self._jog_hold_id = hold_id
                self._jog_action = "a" if action == "start_a" else "b"
                self._jog_duty = duty
            elif hold_id != self._jog_hold_id:
                return {"accepted": False, "status": "refused", "reason": "HOLD_NOT_ACTIVE"}
            now = self.clock()
            if action == "renew" and now - self._jog_last_send < 0.05:
                return {"accepted": False, "status": "throttled", "reason": "RENEWAL_TOO_FAST"}
            await self._write("jog %s %d" % (self._jog_action, self._jog_duty), record=False)
            if self.transport is None:
                self._jog_hold_id = None
                return {"accepted": False, "status": "refused", "reason": "WRITE_FAILED_DISCONNECTED"}
            self._jog_last_send = now
            return {"accepted": False, "status": "sent", "reason": "AWAIT_PICO_JOG_STATE"}

    def _receive_control_ack(self, line):
        if not line.startswith('{') or self._control_pending is None:
            return
        try:
            msg = json.loads(line)
        except ValueError:
            return
        boot, command_id, action, future = self._control_pending
        if (msg.get("type") == "control_ack" and msg.get("boot_id") == boot
                and msg.get("command_id") == command_id and msg.get("action") == action
                and isinstance(msg.get("accepted"), bool) and isinstance(msg.get("reason"), str)
                and not future.done()):
            future.set_result(msg)

    def _finish_hardware(self, accepted, reason, detail, status, keep_pending=False):
        pending = self._hardware_pending
        if pending is None:
            return
        result = {"action": pending["action"], "accepted": accepted, "reason": reason,
                  "detail": detail, "status": status, "boot_id": pending["boot_id"],
                  "request_id": pending.get("request_id"),
                  "source": "BACKEND_WATCHDOG" if reason in
                  ("BACKEND_RESULT_TIMEOUT_STOP_REQUESTED", "PICO_TERMINAL_RESULT_NOT_CORRELATED")
                  else "PICO_STATE" if pending["action"].startswith(("rail_", "sub_"))
                  else "PICO_REPLY"}
        if pending["action"].startswith("motor_"):
            result["strength"] = pending.get("strength", 1)
            result["requested_duty_pct"], result["requested_duration_ms"] = MOTOR_BENCH_SETTINGS.get(result["strength"], (0, 0))
        self.store.last_hardware_test = result
        if not pending["future"].done():
            pending["future"].set_result(result)
        if not keep_pending:
            self._hardware_pending = None
        self.on_change()

    def _receive_hardware_line(self, line):
        if not line or line.startswith("{"):
            return
        match = re.search(r"nominal_match=(\d+); motor interlocks direction=(\d+) end_protection=(\d+) sonar_targets=(\d+)", line)
        if match:
            self.store.motor_safety = dict(self.store.motor_safety or {},
                                       nominal_match=bool(int(match[1])),
                                       direction_verified=bool(int(match[2])),
                                       end_protection_verified=bool(int(match[3])),
                                       sonar_targets_verified=bool(int(match[4])))
        match = re.search(r"status: gates_closed=(\d+)", line)
        if match:
            self.store.motor_safety = dict(self.store.motor_safety or {}, gates_closed=bool(int(match[1])))
        match = re.search(r"HOME/C1 auto=(BLOCKED|ALLOWED_BY_SENSOR_FLAG)", line)
        if match:
            self.store.motor_safety = dict(self.store.motor_safety or {},
                                           home_c1_auto_blocked=match[1] == "BLOCKED")
        if line.startswith("[RSERVO] GP14 PWM="):
            match = re.search(r"GP14 PWM=(OFF|ACTIVE).*last pulse=(\d+)us", line)
            if match:
                self.store.reset_status = dict(self.store.reset_status or {}, pwm=match[1], pulse_us=int(match[2]))
        if line.startswith("[RSERVO] calibration="):
            match = re.search(r"calibration=(ARMED|UNARMED) active=(\d+)", line)
            if match:
                self.store.reset_status = dict(self.store.reset_status or {},
                                               calibration=match[1], active=bool(int(match[2])))
        pending = self._hardware_pending
        if pending is None or pending["boot_id"] != self.store.boot_id:
            return
        action = pending["action"]
        if action.startswith(("rail_", "sub_")) and line.startswith(("[RAIL] ", "[SUB] ")):
            if "REFUSED_QUEUE_FULL" in line:
                self._finish_hardware(False, "QUEUE_FULL", line, "refused")
            return
        if action in RESET_CAL_CMD_IDS and line.startswith("[RSERVO] "):
            if line.startswith("[RSERVO] command queued"):
                self.store.last_hardware_test = {"action": action, "accepted": False,
                                                 "reason": "QUEUED", "detail": line,
                                                 "status": "queued", "boot_id": pending["boot_id"]}
                self.on_change()
                return
            if line.startswith("[RSERVO] ERR busy"):
                self._finish_hardware(False, "QUEUE_FULL", line, "refused")
                return
            match = re.search(r"\bcalibration seq=(\d+) cmd=(\d+) ([A-Z_]+), pulse now=(\d+)us", line)
            if match and int(match[1]) > pending.get("baseline_seq", 0) and int(match[2]) == RESET_CAL_CMD_IDS[action]:
                pulse = int(match[4])
                expected = pending.get("expected_pulse")
                if expected is not None and match[3] == "OK" and pulse != expected:
                    self._finish_hardware(False, "PULSE_MISMATCH", line, "unconfirmed")
                else:
                    ok = match[3] == "OK"
                    self._finish_hardware(ok, match[3], line, "accepted" if ok else "refused")
            return
        if action in RESET_TEST_CMD_IDS and line.startswith("[RESET-TEST] "):
            if line.startswith("[RESET-TEST] command queued") or line.startswith("[RESET-TEST] STOP notified"):
                self.store.last_hardware_test = {"action": action, "accepted": False,
                                                 "reason": "QUEUED", "detail": line,
                                                 "status": "queued", "boot_id": pending["boot_id"]}
                self.on_change()
                return
            if line.startswith("[RESET-TEST] ERR busy"):
                self._finish_hardware(False, "QUEUE_FULL", line, "refused")
                return
            match = re.search(r"\bseq=(\d+) cmd=(\d+) (ACCEPTED|REFUSED) phase=([A-Z]+) reason=([A-Z0-9_]+)", line)
            if match and int(match[1]) > pending.get("baseline_seq", 0) and int(match[2]) == RESET_TEST_CMD_IDS[action]:
                ok = match[3] == "ACCEPTED"
                phase = match[4]
                status = ("completed" if ok and phase == "COMPLETED" else
                          "aborted" if phase == "ABORTED" else
                          "accepted" if ok else "refused")
                self._finish_hardware(ok and (phase != "ABORTED" or action == "reset_stop"), match[5], line, status,
                                      keep_pending=action == "reset_test" and ok and
                                                   phase not in ("COMPLETED", "ABORTED"))
            return
        if action in DEMO_CMD_IDS and line.startswith("[DEMO] "):
            if line.startswith("[DEMO] QUEUED"):
                self.store.last_hardware_test = {"action": action, "accepted": False,
                                                 "reason": "QUEUED", "detail": line,
                                                 "status": "queued", "boot_id": pending["boot_id"]}
                self.on_change()
                return
            match = re.search(r"\bseq=(\d+) cmd=(\d+) (ACCEPTED|REFUSED) reason=([A-Z0-9_]+)", line)
            if match and int(match[1]) > pending.get("baseline_seq", 0) and int(match[2]) == DEMO_CMD_IDS[action]:
                if match[3] == "ACCEPTED" and action.startswith("demo_select_") and ("col=" + action[-1]) not in line:
                    return
                ok = match[3] == "ACCEPTED"
                self._finish_hardware(ok, match[4], line, "accepted" if ok else "refused")
            return
        if action in ("buzzer", "buzz_win", "buzz_lose"):
            kind = {"buzzer": "test", "buzz_win": "win", "buzz_lose": "lose"}[action]
            if line.startswith("[CMD] buzzer %s requested" % kind):
                ok = "GP19 PWM" in line
                self._finish_hardware(ok, "QUEUED" if ok else "BUZZER_GATED_OFF", line,
                                      "queued" if ok else "refused")
            elif line.startswith("[CMD] busy"):
                self._finish_hardware(False, "QUEUE_FULL", line, "refused")
        elif action == "drop":
            if line.startswith("[DSERVO] command queued"):
                self.store.last_hardware_test = {"action": action, "accepted": False,
                                                 "reason": "QUEUED", "detail": line,
                                                 "status": "queued", "boot_id": pending["boot_id"]}
            elif line.startswith("[DSERVO] ERR busy"):
                self._finish_hardware(False, "QUEUE_FULL", line, "refused")
            elif line.startswith("[DSERVO] SG90 GP15 test:"):
                result = line.split("test:", 1)[1].split("|", 1)[0].strip()
                if result == "test started":
                    self._finish_hardware(True, "STARTED", line, "accepted", keep_pending=True)
                elif result.startswith("test done"):
                    self._finish_hardware(True, "CYCLE_REPORTED_DONE", line, "completed")
                else:
                    self._finish_hardware(False, "PICO_REFUSED_OR_ABORTED", line, "refused")
        elif action == "reset_status":
            if line.startswith("[RSERVO] GP14 PWM="):
                self._finish_hardware(True, "STATUS_RECEIVED", line, "completed")
            elif line.startswith("[RSERVO] no status yet"):
                self._finish_hardware(False, "STATUS_UNAVAILABLE", line, "refused")
        elif action.startswith("motor_") and line.startswith("[MOTOR-BENCH] "):
            result = line.split(" ", 2)[1]
            if result == "QUEUED":
                self.store.last_hardware_test = {"action": action, "accepted": False, "reason": "QUEUED",
                                                 "detail": line, "status": "queued", "boot_id": pending["boot_id"]}
                self.on_change()
                return
            level_match = re.search(r"\blevel=(\d+)\b", line)
            if action in ("motor_arm", "motor_a", "motor_b") and result in ("ARMED", "STARTED_A", "STARTED_B", "COMPLETED") and (
                    level_match is None or int(level_match[1]) != pending.get("strength", 1)):
                return  # stale or legacy reply cannot acknowledge this fixed-strength command
            if action == "motor_status" and result == "STATUS":
                self._finish_hardware(True, "STATUS_RECEIVED", line, "completed")
            elif result.startswith("REFUSED") or result in ("ABORTED_FAULT", "ARM_EXPIRED"):
                self._finish_hardware(False, result, line, "refused")
            elif action == "motor_arm" and result == "ARMED":
                self._finish_hardware(True, result, line, "accepted")
            elif action in ("motor_a", "motor_b") and result == ("STARTED_A" if action == "motor_a" else "STARTED_B"):
                self._finish_hardware(True, result, line, "accepted", keep_pending=True)
            elif action in ("motor_a", "motor_b") and result == "COMPLETED":
                self._finish_hardware(True, "PULSE_REPORTED_COMPLETE", line, "completed")
            elif action == "motor_stop" and result == "STOPPED":
                self._finish_hardware(True, result, line, "completed")

    def _receive_rail_state(self):
        pending = self._hardware_pending
        if not pending or not pending["action"].startswith(("rail_", "sub_")) or pending["boot_id"] != self.store.boot_id:
            return
        rail = ((self.store.state or {}).get("auto_rail") or {})
        action = pending["action"]
        if action in GAME_SEQ_ACTIONS:
            # Game commands answer through auto_rail.game.seq/reason (a refusal moves nothing).
            game = rail.get("game") or {}
            if game.get("seq", 0) <= pending.get("baseline_game_seq", 0):
                return
            reason = game.get("reason", "UNKNOWN")
            ok = reason in GAME_SEQ_ACTIONS[action]
            self._finish_hardware(ok, reason, game.get("state", "NONE"),
                                  ("accepted" if action == "rail_game_drop" else "completed") if ok else "refused")
            return
        if rail.get("result_seq", 0) <= pending.get("baseline_seq", 0):
            return
        phase, reason = rail.get("phase"), rail.get("reason", "UNKNOWN")
        if action in ("rail_c1", "rail_c2", "rail_c3", "rail_reverse_c2", "sub_c1", "sub_c2", "sub_c3",
                      "rail_sequence", "rail_full", "sub_sequence", "sub_full"):
            expected = {"rail_c1": 1, "rail_c2": 2, "rail_c3": 3, "rail_reverse_c2": 0,
                        "sub_c1": 1, "sub_c2": 2, "sub_c3": 3}.get(action)
            if rail.get("move_id", 0) <= pending.get("baseline_move_id", 0):
                if phase not in ("REFUSED", "FAULT"):
                    return
            elif expected is not None and rail.get("column") != expected:
                return
        if action in ("rail_stop", "sub_stop"):
            self._finish_hardware(phase == "STOPPED", reason, phase, "completed" if phase == "STOPPED" else "refused")
        elif action == "rail_retreat" and phase == "FAULT" and reason == "LIMIT_SEEK_GP18_REACHED_RETURN_PENDING":
            # GP18 found: the Pico now returns HOME on its own (fault stays latched).
            self._finish_hardware(True, reason, phase, "completed")
        elif phase in ("REFUSED", "FAULT", "STOPPED"):
            self._finish_hardware(False, reason, phase, "refused" if phase == "REFUSED" else "aborted")
        elif action == "rail_reference" and phase == "IDLE" and reason == "HOME_WITNESSED_SONAR_ONLY":
            self._finish_hardware(True, reason, phase, "completed")
        elif action == "rail_manual_home" and phase == "IDLE" and reason == "MANUAL_HOME_OPERATOR_CONFIRMED_POSITION_UNVERIFIED":
            self._finish_hardware(True, reason, phase, "completed")
        elif action in ("rail_manual_c1", "rail_manual_c2", "rail_manual_c3") and phase == "IDLE" and reason == "MANUAL_COLUMN_OPERATOR_CONFIRMED_POSITION_UNVERIFIED":
            self._finish_hardware(True, reason, phase, "completed")
        elif action in ("rail_c1", "rail_c2", "rail_c3", "rail_home", "rail_reverse_c2") and phase == "TIMED_DONE" and reason == "TIMED_RUN_COMPLETE_POSITION_UNVERIFIED":
            self._finish_hardware(True, reason, phase, "completed")
        elif action in ("rail_cal_approach", "rail_cal_cruise") and phase == "IDLE" and reason in (
                "APPROACH_SPEED_CAPTURED_FROM_SETTLED_JOG", "CRUISE_SPEED_CAPTURED_FROM_SETTLED_JOG"):
            self._finish_hardware(True, reason, phase, "completed")
        elif action == "rail_calibrate" and phase == "IDLE" and reason == "GUIDED_CALIBRATION_ARMED_NO_MOTOR_COMMAND":
            self._finish_hardware(True, reason, phase, "accepted")
        elif action == "rail_cal_save" and phase == "IDLE" and reason == "MEASURED_CALIBRATION_SAVED_FLASH":
            self._finish_hardware(True, reason, phase, "completed")
        elif action in ("rail_arm", "sub_arm") and phase == "ARMED":
            self._finish_hardware(True, reason, phase, "accepted")
        elif (phase == "ARRIVED" and action not in ("rail_sequence", "rail_full", "sub_sequence", "sub_full")
              and (not action.startswith("sub_") or reason == "ARRIVED_AND_DROP_CLOSED_BENCH_COUNTED")) or reason in ("SEQUENCE_COMPLETED", "SUBSYSTEM_SEQUENCE_COMPLETED"):
            self._finish_hardware(True, reason, phase, "completed")
        elif phase in ("MOVING", "APPROACHING", "SENSOR_PAUSE", "STOPPING", "VERIFY", "PAUSE", "DROP_WAIT", "TIMED_DEADTIME", "TIMED_MOVING"):
            if not pending["future"].done():
                self._finish_hardware(True, reason, phase, "accepted", keep_pending=True)

    async def hardware_test(self, action, confirmed_unloaded=False, strength=1, confirmed_no_movement=False,
                            confirmed_manual=False, confirmed_reset=False, confirmed_rail=False,
                            request_id=None, game_player=False):
        """Fixed serial diagnostics and one-shot unloaded motor bench actions. No retry.
        game_player=True: the one player phone; only PLAYER_ACTIONS, and only inside an active
        game that the operator started (with the HOME / clear rail / 12 V cutoff confirmation)."""
        if action not in HARDWARE_TEST_COMMANDS:
            return {"accepted": False, "reason": "INVALID_ACTION", "status": "refused"}
        if game_player and action not in PLAYER_ACTIONS:
            return {"accepted": False, "reason": "NOT_A_PLAYER_ACTION", "status": "refused"}
        if type(strength) is not int or strength not in MOTOR_BENCH_SETTINGS:
            return {"accepted": False, "reason": "INVALID_STRENGTH", "status": "refused"}
        hello = self.store.hello or {}
        if (self.store.source != "pico" or self.transport is None or not self.store.control_ready or
                not self.store.connected or hello.get("board") != "pico_w" or
                not str(hello.get("fw", "")).startswith("team71")):
            return {"accepted": False, "reason": "LIVE_PICO_REQUIRED", "status": "refused"}
        if action.startswith("motor_") and hello.get("bench_proto") != 2:
            return {"accepted": False, "reason": "FIRMWARE_UPDATE_REQUIRED", "status": "refused"}
        if action in DEMO_CMD_IDS and "manual_demo" not in (self.store.state or {}):
            return {"accepted": False, "reason": "FIRMWARE_UPDATE_REQUIRED", "status": "refused"}
        if action == "demo_select_1" and "manual_demo_detail" not in (self.store.state or {}):
            return {"accepted": False, "reason": "FIRMWARE_UPDATE_REQUIRED", "status": "refused"}
        if action in RESET_TEST_CMD_IDS or action in RESET_CAL_CMD_IDS:
            if "reset_test" not in (self.store.state or {}):
                return {"accepted": False, "reason": "FIRMWARE_UPDATE_REQUIRED", "status": "refused"}
        if action in RESET_CAL_CMD_IDS and "calibration_seq" not in ((self.store.state or {}).get("reset_test") or {}):
            return {"accepted": False, "reason": "FIRMWARE_UPDATE_REQUIRED", "status": "refused"}
        if action == "reset_test" and confirmed_reset is not True:
            return {"accepted": False, "reason": "PHYSICAL_RESET_VERIFICATION_CONFIRMATION_REQUIRED", "status": "refused"}
        if action in ("rail_manual_c1", "rail_manual_c2", "rail_manual_c3") and confirmed_rail is not True:
            return {"accepted": False, "reason": "MOTOR_POWER_OFF_AND_PHYSICAL_COLUMN_CONFIRMATION_REQUIRED", "status": "refused"}
        if action in ("rail_reference", "rail_manual_home") and confirmed_rail is not True:
            return {"accepted": False, "reason": "MOTOR_POWER_OFF_AND_PHYSICAL_HOME_CONFIRMATION_REQUIRED", "status": "refused"}
        if action == "rail_reverse_c2" and confirmed_rail is not True:
            return {"accepted": False, "reason": "PHYSICAL_C2_AND_CUTOFF_CONFIRMATION_REQUIRED", "status": "refused"}
        if action == "rail_retreat" and confirmed_rail is not True:
            return {"accepted": False, "reason": "LEFT_RETREAT_GP18_AND_CUTOFF_CONFIRMATION_REQUIRED", "status": "refused"}
        if action in ("rail_cal_approach", "rail_cal_cruise", "rail_calibrate", "rail_cal_save") and confirmed_rail is not True:
            return {"accepted": False, "reason": "PROTECTED_CENTRAL_JOG_CONFIRMATION_REQUIRED", "status": "refused"}
        if action in ("rail_arm", "sub_arm") and confirmed_rail is not True:
            return {"accepted": False, "reason": "GP18_AND_PHYSICAL_CUTOFF_CONFIRMATION_REQUIRED", "status": "refused"}
        if action == "reset_cal_start" and confirmed_reset is not True:
            return {"accepted": False, "reason": "ATTACHED_SERVO_CUTOFF_CONFIRMATION_REQUIRED", "status": "refused"}
        if action == "demo_on" and confirmed_manual is not True:
            return {"accepted": False, "reason": "MOTOR_POWER_OFF_AND_GATE_CLOSED_CONFIRMATION_REQUIRED", "status": "refused"}
        if action == "motor_arm" and confirmed_unloaded is not True:
            return {"accepted": False, "reason": "UNLOADED_CONFIRMATION_REQUIRED", "status": "refused"}
        if action == "motor_arm" and strength > 1 and confirmed_no_movement is not True:
            return {"accepted": False, "reason": "PREVIOUS_NO_MOVEMENT_CONFIRMATION_REQUIRED", "status": "refused"}
        if action in ("motor_stop", "reset_stop", "rail_stop", "sub_stop") and self._hardware_pending is not None:
            self._finish_hardware(False, "STOP_REQUESTED", "STOP superseded the pending bench request", "unconfirmed")
        if self._hardware_pending is not None or (self._control_pending is not None and action not in ("motor_stop", "reset_stop", "rail_stop", "sub_stop")):
            return {"accepted": False, "reason": "BUSY", "status": "refused"}
        now = self.clock()
        state = self.store.state or {}
        motion = state.get("motion") or {}
        demo = state.get("manual_demo") or {}
        reset = state.get("reset_test") or {}
        rail = state.get("auto_rail") or {}
        if action == "rail_reverse_c2":
            if rail.get("end_verified") is not True:
                return {"accepted": False, "reason": "RIGHT_ROUTE_REQUIRES_INDEPENDENT_HOME_END_CUTOFF", "status": "refused"}
            if rail.get("reverse_c2_ready") is not True:
                return {"accepted": False, "reason": "REVERSE_C2_REQUIRES_COMPLETED_HOME_C2_RUN", "status": "refused"}
            calibration = rail.get("calibration") or []
            if len(calibration) < 4 or not isinstance(calibration[3], list) or len(calibration[3]) < 4 or calibration[3][3] != 1:
                return {"accepted": False, "reason": "MEASURED_RIGHT_CRUISE_CALIBRATION_REQUIRED", "status": "refused"}
            if (rail.get("last_home_c2_on_ms") or 0) > 9000:
                return {"accepted": False, "reason": "REVERSE_C2_EQUAL_TIME_EXCEEDS_RIGHT_WATCHDOG", "status": "refused"}
            right = calibration[3]
            try:
                projected_cm = float(right[1]) * float(rail.get("last_home_c2_on_ms") or 0) / 1000.0 + float(right[2])
            except (TypeError, ValueError):
                projected_cm = float("inf")
            if not math.isfinite(projected_cm) or abs(projected_cm - 7.60) > 0.10:
                return {"accepted": False, "reason": "REVERSE_C2_EQUAL_TIME_RIGHT_PROFILE_MISMATCH", "status": "refused"}
        game = rail.get("game") or {}
        if action.startswith("rail_game_") and "game" not in rail:
            return {"accepted": False, "reason": "FIRMWARE_UPDATE_REQUIRED", "status": "refused"}
        if action == "rail_game_start" and confirmed_rail is not True and not game_player:
            return {"accepted": False, "reason": "HOME_CLEAR_RAIL_AND_CUTOFF_CONFIRMATION_REQUIRED", "status": "refused"}
        if game_player and action == "rail_game_start":
            # PLAY on the phone: a new round from the Pico's tracked position. The Pico only trusts
            # it shortly after an operator HOME confirmation, a completed move or a drop
            # (60 s lease); otherwise the operator checks HOME first (no confirmation by the player).
            if game.get("active") is True:
                return {"accepted": False, "reason": "GAME_ALREADY_ACTIVE", "status": "refused"}
            if game.get("state") in ("HOMING_COUNTDOWN", "RETURNING_HOME"):
                return {"accepted": False, "reason": "RAIL_RETURNING_HOME", "status": "refused"}
            if rail.get("phase") in RAIL_BUSY_PHASES:
                return {"accepted": False, "reason": "RAIL_BUSY_WAIT", "status": "refused"}
            if rail.get("manual_ref_valid") is not True:
                return {"accepted": False, "reason": "ASK_THE_OPERATOR_TO_CONFIRM_HOME", "status": "refused"}
        elif game_player and action != "rail_stop":
            if game.get("active") is not True:
                return {"accepted": False, "reason": "GAME_NOT_ACTIVE_ASK_THE_OPERATOR", "status": "refused"}
            if game.get("state") in ("HOMING_COUNTDOWN", "RETURNING_HOME"):
                return {"accepted": False, "reason": "RAIL_RETURNING_HOME", "status": "refused"}
            if rail.get("phase") in RAIL_BUSY_PHASES:
                return {"accepted": False, "reason": "RAIL_BUSY_WAIT", "status": "refused"}
            if action in ("rail_c1", "rail_c2", "rail_c3"):
                column = int(action[-1])
                counts = game.get("counts") or [0, 0, 0]
                if len(counts) == 3 and counts[column - 1] >= game.get("per_column", 3):
                    return {"accepted": False, "reason": "COLUMN_FULL_CHOOSE_ANOTHER", "status": "refused"}
                if rail.get("position") == "C%d" % column:
                    return {"accepted": False, "reason": "ALREADY_AT_THIS_COLUMN", "status": "refused"}
        # Inside an operator-started game the start confirmation covers the player's column runs.
        if (action in ("rail_c1", "rail_c2", "rail_c3", "rail_home") and rail.get("manual_ref_valid") is True and
                confirmed_rail is not True and not (game_player and game.get("active") is True)):
            return {"accepted": False, "reason": "CLEAR_RAIL_AND_PHYSICAL_12V_CUTOFF_CONFIRMATION_REQUIRED", "status": "refused"}
        if action in ("rail_cal_approach", "rail_cal_cruise"):
            jog = state.get("manual_jog") or {}
            if (jog.get("phase") != "STOPPED" or (jog.get("motor_on_ms") or 0) < 300 or
                    motion.get("pwm_pct") != 0 or motion.get("gp18_high") is not False or
                    motion.get("fault") is not False):
                return {"accepted": False, "reason": "SETTLED_PROTECTED_JOG_REQUIRED", "status": "refused"}
        if action.startswith(("rail_", "sub_")) and "auto_rail" not in state:
            return {"accepted": False, "reason": "FIRMWARE_UPDATE_REQUIRED", "status": "refused"}
        if action in RESET_CAL_CMD_IDS:
            if (motion.get("moving") or motion.get("pwm_pct") != 0 or motion.get("fault") or
                    motion.get("gp18_high") is not False or demo.get("active") or
                    state.get("phase") not in ("HOMING", "IDLE") or state.get("total") != 0 or
                    reset.get("phase") in ("STARTED", "OPENING", "OPEN", "HOLDING", "CLOSING")):
                return {"accepted": False, "reason": "RESET_CAL_SAFETY_INTERLOCK", "status": "refused"}
            if action == "reset_cal_start" and (reset.get("calibration_active") or reset.get("pwm_active")):
                return {"accepted": False, "reason": "RESET_ALREADY_ARMED", "status": "refused"}
            if action != "reset_cal_start":
                if not reset.get("calibration_active") or reset.get("pwm_active") is not True:
                    return {"accepted": False, "reason": "RESET_CAL_NOT_ACTIVE", "status": "refused"}
                pulse = reset.get("pulse_us")
                if not isinstance(pulse, int) or not 500 <= pulse <= 1150:
                    return {"accepted": False, "reason": "RESET_PULSE_UNKNOWN", "status": "refused"}
                if action == "reset_step_down" and pulse <= 500 or action == "reset_step_up" and pulse >= 1150:
                    return {"accepted": False, "reason": "RESET_PULSE_BOUND", "status": "refused"}
        if action == "reset_test" and (motion.get("moving") or motion.get("pwm_pct") != 0 or
                                        motion.get("fault") or motion.get("gp18_high") is not False or
                                        demo.get("drop_running") or state.get("phase") not in ("HOMING", "IDLE") or
                                        state.get("total") != 0):
            return {"accepted": False, "reason": "RESET_TEST_SAFETY_INTERLOCK", "status": "refused"}
        if action.startswith("demo_") and action not in ("demo_on", "demo_off", "demo_status") and not demo.get("active"):
            return {"accepted": False, "reason": "MANUAL_DEMO_OFF", "status": "refused"}
        if action == "demo_drop":
            column = demo.get("selected_column")
            if column not in (1, 2, 3):
                return {"accepted": False, "reason": "SELECT_COLUMN_1_TO_3", "status": "refused"}
            if demo.get("drop_running"):
                return {"accepted": False, "reason": "DROP_ALREADY_RUNNING", "status": "refused"}
            if (demo.get("counts") or [0, 0, 0])[column - 1] >= 3:
                return {"accepted": False, "reason": "BENCH_COLUMN_FULL", "status": "refused"}
            if not demo.get("aligned"):
                return {"accepted": False, "reason": "NOT_STABLY_ALIGNED", "status": "refused"}
        if action.startswith("demo_") and action not in ("demo_off", "demo_status") and (
                motion.get("moving") or motion.get("pwm_pct") != 0 or motion.get("fault") or
                motion.get("gp18_high") is not False):
            return {"accepted": False, "reason": "MANUAL_DEMO_SAFETY_INTERLOCK", "status": "refused"}
        if action == "drop" and (reset.get("phase") in ("STARTED", "OPENING", "OPEN", "HOLDING", "CLOSING") or
                                  state.get("phase") not in ("HOMING", "IDLE") or
                                  state.get("total") != 0 or motion.get("moving") or motion.get("fault") or
                                  motion.get("pwm_pct") != 0):
            return {"accepted": False, "reason": "DROP_TEST_INTERLOCK", "status": "refused"}
        if action in ("motor_arm", "motor_a", "motor_b") and (
                reset.get("phase") in ("STARTED", "OPENING", "OPEN", "HOLDING", "CLOSING") or
                state.get("phase") not in ("HOMING", "IDLE") or state.get("total") != 0 or
                motion.get("fault") is not False or motion.get("gp18_high") is not False or
                (motion.get("moving") and not motion.get("bench_running"))):
            return {"accepted": False, "reason": "MOTOR_BENCH_INTERLOCK", "status": "refused"}
        if action in ("motor_a", "motor_b") and motion.get("bench_armed") is not True:
            return {"accepted": False, "reason": "MOTOR_BENCH_NOT_ARMED", "status": "refused"}
        if action in ("motor_a", "motor_b") and motion.get("bench_level", 1) != strength:
            return {"accepted": False, "reason": "ARMED_STRENGTH_MISMATCH", "status": "refused"}
        if action == "motor_arm" and strength > 1 and motion.get("bench_completed_level", 0) < strength - 1:
            return {"accepted": False, "reason": "LOWER_LEVEL_NOT_COMPLETED", "status": "refused"}
        # Rate limit last: every refusal above sends nothing and names the real reason.
        if now - self._hardware_last.get(action, float("-inf")) < HARDWARE_TEST_COOLDOWN_S[action]:
            return {"accepted": False, "reason": "RATE_LIMIT", "status": "refused"}
        future = asyncio.get_running_loop().create_future()
        self._hardware_pending = {"action": action, "boot_id": self.store.boot_id,
                                  "future": future, "sent_at": now, "strength": strength,
                                  "request_id": request_id, "baseline_move_id": rail.get("move_id", 0),
                                  "baseline_game_seq": (rail.get("game") or {}).get("seq", 0),
                                  "baseline_seq": reset.get("calibration_seq", 0) if action in RESET_CAL_CMD_IDS else
                                                  reset.get("seq", 0) if action in RESET_TEST_CMD_IDS else
                                                  demo.get("seq", 0) if action in DEMO_CMD_IDS else
                                                  rail.get("result_seq", 0) if action.startswith(("rail_", "sub_")) else motion.get("bench_result_seq", 0),
                                  "expected_pulse": 1150 if action == "reset_cal_start" else
                                                    reset.get("pulse_us", 0) + (-50 if action == "reset_step_down" else 50)
                                                    if action in ("reset_step_down", "reset_step_up") else None}
        self._hardware_last[action] = now
        self.store.last_hardware_test = {"action": action, "accepted": False, "reason": "SENT_TO_PICO",
                                         "detail": "Waiting for Pico reply", "status": "sent", "boot_id": self.store.boot_id,
                                         "request_id": request_id}
        self.on_change()
        command = HARDWARE_TEST_COMMANDS[action]
        if action == "motor_arm" and strength > 1:
            command += " " + str(strength)
        await self._write(command, record=False)
        try:
            result = await asyncio.wait_for(future, 3.0)
        except asyncio.TimeoutError:
            pending = self._hardware_pending or {}
            current_seq = ((self.store.state or {}).get("motion") or {}).get("bench_result_seq", 0)
            reason = ("MOTOR_REPLY_NOT_SEEN" if current_seq > pending.get("baseline_seq", 0) else "MOTOR_TASK_NO_RESULT") if action.startswith("motor_") else "PICO_REPLY_TIMEOUT"
            detail = "No matching Pico reply; motor result seq=%s (was %s). Check MOTOR STATUS and firmware version." % (
                current_seq, pending.get("baseline_seq", 0)) if action.startswith("motor_") else "No matching Pico reply"
            self._finish_hardware(False, reason, detail, "unconfirmed")
            result = self.store.last_hardware_test
        return result

    async def start_game(self, confirmed_rail=False, request_id=None):
        """Operator only: the carriage is seen at HOME with the motor off, the rail is clear and the
        operator holds the 12 V cutoff for the whole game. Confirms HOME, then starts a game (0/9)."""
        rail = ((self.store.state or {}).get("auto_rail") or {})
        refused = {"action": "rail_game_start", "accepted": False, "status": "refused"}
        if confirmed_rail is not True:
            return dict(refused, reason="HOME_CLEAR_RAIL_AND_CUTOFF_CONFIRMATION_REQUIRED")
        if "game" not in rail:
            return dict(refused, reason="FIRMWARE_UPDATE_REQUIRED")
        if (rail.get("game") or {}).get("active") is True:
            return dict(refused, reason="GAME_ALREADY_ACTIVE_END_IT_FIRST")
        home = await self.hardware_test("rail_manual_home", confirmed_rail=True, request_id=request_id)
        if not home.get("accepted"):
            return dict(home, action="rail_game_start")
        return await self.hardware_test("rail_game_start", confirmed_rail=True, request_id=request_id)

    async def control(self, action):
        """Send once, wait for Pico ACK. Never retry a motion or gate command."""
        if action not in CONTROL_ACTIONS:
            return {"accepted": False, "reason": "INVALID_ACTION"}
        if self._hardware_pending is not None:
            return {"accepted": False, "reason": "HARDWARE_TEST_BUSY"}
        if self._control_lock.locked():
            return {"accepted": False, "reason": "BUSY"}
        async with self._control_lock:
            hello = self.store.hello or {}
            if (self.transport is None or not self._seen_hello or not self._seen_state or
                    not self.store.connected or self.store.state is None or
                    (self.store.source == "pico" and
                     (hello.get("board") != "pico_w" or
                      not str(hello.get("fw", "")).startswith("team71")))):
                return {"accepted": False, "reason": "DISCONNECTED_OR_WRONG_DEVICE"}
            boot = self.store.boot_id
            self._last_command_id = max(self._last_command_id + 1, time.time_ns() // 1_000_000 * 1000)
            command_id = self._last_command_id
            future = asyncio.get_running_loop().create_future()
            self._control_pending = (boot, command_id, action, future)
            line = json.dumps({"type": "control", "boot_id": boot,
                               "command_id": command_id, "action": action}, separators=(",", ":"))
            try:
                await self._write(line)
                result = await asyncio.wait_for(future, CONTROL_TIMEOUT_S)
            except asyncio.TimeoutError:
                result = {"accepted": False, "reason": "ACK_TIMEOUT"}
            finally:
                self._control_pending = None
            result = dict(result, action=action, command_id=command_id, boot_id=boot)
            self.store.last_control = result
            self.on_change()
            return result
