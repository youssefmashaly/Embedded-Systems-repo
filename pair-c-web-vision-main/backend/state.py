"""
state.py - keeps the LATEST machine state reported by the Pico (or the simulator).

This file has NO networking and NO timers of its own: every function receives `now`
(seconds, from time.monotonic()) so the logic is easy to test.

Rules implemented here (docs/COMMUNICATION_PROTOCOL.md section 4):
  - only lines starting with "{" are protocol; other lines are debug logs
  - malformed / oversized lines are dropped and counted, never crash
  - "hello" starts a new boot; the first "state" after it replaces everything
  - messages carrying a boot_id from a PREVIOUS boot are dropped
  - no "state" for 3 s  => connected = False
  - one validation at a time; duplicates, already-answered ids and old boots are ignored

The dashboard only DISPLAYS this. Nothing in here can change the machine.
"""

import json
from collections import deque

MAX_LINE_BYTES = 8192         # full Pico state includes rail (route plans, GP18 return), jog, sonar, demo and reset snapshots
DISCONNECT_AFTER_S = 3.0      # protocol section 4.2
ALLOWED_RESULTS = ("valid", "invalid", "error")

# The 14 Pico FSM phase names (protocol section 5) and the text the dashboard shows.
PHASE_TEXT = {
    "HOMING": "HOMING — Position setup required",
    "IDLE": "Idle",
    "MOVING": "Moving to Column {col}",
    "READY": "Ready to drop",
    "DROP_OPENING": "Dropping",
    "DROP_HOLDING": "Dropping",
    "DROP_CLOSING": "Dropping",
    "FULL": "Nine pieces complete",
    "VALIDATING": "Validating image...",
    "WIN": "You Win!",
    "CAMERA_ERROR": "Camera / validation error",
    "RESET_OPENING": "Resetting",
    "RESET_HOLDING": "Resetting",
    "RESET_CLOSING": "Resetting",
    "FAULT": "Hardware error",
}


def parse_line(line):
    """Turn one text line into ("json", dict) / ("debug", text) / ("malformed", reason)."""
    text = line.strip()
    if not text:
        return ("empty", None)
    if len(text.encode("utf-8", errors="replace")) > MAX_LINE_BYTES:
        return ("malformed", "line longer than %d bytes" % MAX_LINE_BYTES)
    if not text.startswith("{"):
        return ("debug", text)          # e.g. Pair B's "[  1.234] ..." log lines
    try:
        msg = json.loads(text)
    except ValueError:
        return ("malformed", "not valid JSON")
    if not isinstance(msg, dict) or not isinstance(msg.get("type"), str):
        return ("malformed", "JSON object without a 'type'")
    return ("json", msg)


def _is_int(x):
    # bool is a subclass of int in Python; we do not want true/false as numbers
    return isinstance(x, int) and not isinstance(x, bool)


def check_state(msg):
    """Light sanity check of a 'state' message. Returns an error text or None if OK."""
    if not isinstance(msg.get("phase"), str):
        return "state.phase missing"
    counts = msg.get("counts")
    if not (isinstance(counts, list) and len(counts) == 3 and all(_is_int(c) for c in counts)):
        return "state.counts must be 3 integers"
    if not _is_int(msg.get("total")):
        return "state.total must be an integer"
    sel = msg.get("selected_column")
    if sel is not None and not _is_int(sel):
        return "state.selected_column must be an integer"
    return None


class MachineStore:
    """Latest known machine state + link bookkeeping. Used from ONE asyncio loop only."""

    def __init__(self, source):
        assert source in ("pico", "sim")
        self.source = source            # every value we show carries this label
        self.transport_kind = "simulator" if source == "sim" else "usb"
        self.pico_ip = None
        self.link = "starting"          # text about the serial/simulator link
        self.boot_id = None             # current boot of the Pico
        self.old_boot_ids = set()       # boots we have left behind
        self.hello = None               # last hello message
        self.state = None               # last good state message (dict) or None
        self.last_state_at = None       # monotonic time of last good state
        self.connected = False
        self.control_ready = False
        self.last_control = None
        self.last_hardware_test = None
        self.reset_status = None
        self.motor_safety = None
        self.camera_readiness = "NOT_VERIFIED"
        self.vision_source = None       # function -> live camera state (backend/camera_watch.py), or None = no live camera
        self.malformed = 0
        self.stale = 0                  # messages dropped because of an old boot_id
        self.last_malformed = None
        self.debug_lines = deque(maxlen=30)
        self.events = deque(maxlen=20)  # recent events + notes for the dashboard
        # validation bookkeeping (only for the current boot)
        self.answered = set()           # request ids already answered in this boot
        self.busy_request = None        # request id we are validating now
        self.queued_request = None      # at most one waiting request (latest wins)
        self.last_validation = None     # {"request_id", "result", "reason", "sent"}

    # ---------------------------------------------------------------- boots
    def _start_boot(self, boot_id, why):
        if self.boot_id is not None:
            self.old_boot_ids.add(self.boot_id)
        self.boot_id = boot_id
        self.state = None               # first state after this replaces everything
        self.last_state_at = None
        self.connected = False
        self.control_ready = False
        self.last_control = None
        self.last_hardware_test = None
        self.reset_status = None
        self.motor_safety = None
        self.answered = set()
        self.busy_request = None        # a running validation is now stale; bridge won't send it
        self.queued_request = None
        self._note("new boot %s (%s)" % (boot_id, why))

    def _check_boot(self, msg):
        """True if the message belongs to the current boot (adopting a new one if needed)."""
        b = msg.get("boot_id")
        if b is None:
            return True                 # field missing: accept (unknown fields rule)
        if b in self.old_boot_ids:
            self.stale += 1
            return False
        if b != self.boot_id:
            # A boot we never saw a hello for (e.g. backend started after the Pico).
            self._start_boot(b, "seen in %s without hello" % msg.get("type"))
        return True

    def _note(self, text):
        self.events.append(text)

    # ---------------------------------------------------------------- input
    def handle_line(self, line, now):
        """Process one line from the Pico. Returns a list of actions for the bridge:
        ("validate", request_id, boot_id) means: run the camera check for this request."""
        kind, val = parse_line(line)
        if kind == "empty":
            return []
        if kind == "debug":
            self.debug_lines.append(val)
            return []
        if kind == "malformed":
            self._bad(val)
            return []
        msg = val
        t = msg["type"]
        if t == "hello":
            b = msg.get("boot_id")
            if b is None:
                self._bad("hello without boot_id")
                return []
            if b in self.old_boot_ids:
                self.stale += 1
                return []
            self.hello = msg
            if b != self.boot_id:
                self._start_boot(b, "hello")
            return []
        if t == "state":
            problem = check_state(msg)
            if problem:
                self._bad(problem)
                return []
            if not self._check_boot(msg):
                return []
            self.state = msg
            self.last_state_at = now
            if not self.connected:
                self.connected = True
                self._note("controller connected")
            return []
        if t == "event":
            if not self._check_boot(msg):
                return []
            name = msg.get("name")
            self._note("event: %s" % name)
            if name == "validation_requested":
                return self._on_validation_requested(msg.get("request_id"))
            return []
        # unknown type: ignore (protocol: unknown things must be ignored)
        return []

    def _bad(self, reason):
        self.malformed += 1
        self.last_malformed = reason

    # ---------------------------------------------------------------- timing
    def tick(self, now):
        """Call often. Returns True if something visible changed (went disconnected)."""
        if self.connected and (self.last_state_at is None or now - self.last_state_at > DISCONNECT_AFTER_S):
            self.connected = False
            self._note("controller disconnected (no state for %.0f s)" % DISCONNECT_AFTER_S)
            return True
        return False

    # ---------------------------------------------------------------- validation
    def _on_validation_requested(self, request_id):
        if not _is_int(request_id) or request_id <= 0:
            self._bad("validation_requested without a valid request_id")
            return []
        if request_id in self.answered or request_id == self.busy_request:
            self._note("ignored duplicate validation request %d" % request_id)
            return []
        if self.busy_request is not None:
            # never two validations in parallel: keep only the newest waiting one
            self.queued_request = request_id
            self._note("validation %d queued (busy with %d)" % (request_id, self.busy_request))
            return []
        self.busy_request = request_id
        return [("validate", request_id, self.boot_id)]

    def finish_validation(self, request_id, boot_id, result, reason, wrong_cells=None):
        """Called when the validator is done. Returns (send_to_pico, next_actions).
        wrong_cells: cell numbers 1-9 the camera check found wrong (only kept for "invalid")."""
        if result not in ALLOWED_RESULTS:
            reason = "validator returned %r, treated as error" % (result,)
            result = "error"
        cells = []
        if result == "invalid" and isinstance(wrong_cells, (list, tuple)):
            cells = sorted({c for c in wrong_cells if _is_int(c) and 1 <= c <= 9})
        current = (boot_id == self.boot_id and request_id == self.busy_request)
        if not current:
            # The Pico rebooted (or the request was dropped) while we were working.
            self._note("dropped stale result for request %s (boot %s)" % (request_id, boot_id))
            return (False, [])
        superseded = self.queued_request is not None
        send = not superseded            # a newer request exists: the Pico no longer waits for this one
        self.answered.add(request_id)
        self.busy_request = None
        self.last_validation = {"request_id": request_id, "result": result,
                                "reason": reason, "wrong_cells": cells, "sent": send}
        self._note("validation %d -> %s%s" % (request_id, result, "" if send else " (superseded, not sent)"))
        next_actions = []
        if superseded:
            nxt = self.queued_request
            self.queued_request = None
            next_actions = self._on_validation_requested(nxt)
        return (send, next_actions)

    # ---------------------------------------------------------------- output
    def phase_text(self):
        if not self.state:
            return None
        phase = self.state.get("phase")
        text = PHASE_TEXT.get(phase, "Unknown phase %s" % phase)
        return text.replace("{col}", str(self.state.get("selected_column")))

    def snapshot(self, now):
        """Everything the browser needs, as one JSON-able dict. Read-only."""
        age = None if self.last_state_at is None else round(now - self.last_state_at, 1)
        return {
            "type": "snapshot",
            "source": self.source,          # "pico" = real board, "sim" = simulator
            "transport": self.transport_kind,
            "pico_ip": self.pico_ip,
            "link": self.link,
            "connected": self.connected,
            "control_ready": self.control_ready,
            "last_state_age_s": age,
            "boot_id": self.boot_id,
            "hello": self.hello,
            "state": self.state,            # exactly what the Pico said (or None)
            "last_control": self.last_control,
            "last_hardware_test": self.last_hardware_test,
            "reset_status": self.reset_status,
            "motor_safety": self.motor_safety,
            "camera_readiness": self.camera_readiness,
            "vision": self.vision_source() if self.vision_source else None,   # information only, never sent to the Pico
            "phase_text": self.phase_text(),
            "validation": {
                "busy_request": self.busy_request,
                "queued_request": self.queued_request,
                "last": self.last_validation,
            },
            "stats": {
                "malformed": self.malformed,
                "last_malformed": self.last_malformed,
                "stale": self.stale,
            },
            "debug_lines": list(self.debug_lines),
            "events": list(self.events),
        }
