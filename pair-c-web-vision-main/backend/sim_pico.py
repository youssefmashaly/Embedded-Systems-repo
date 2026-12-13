"""
sim_pico.py - a FAKE Pico for testing without hardware. Everything it sends is labelled
source="sim" by the backend and the dashboard shows a SIMULATED badge.

It speaks the protocol of docs/COMMUNICATION_PROTOCOL.md v0.1:
  - "hello" with a random boot_id at start
  - "state" on every change + heartbeat (every 0.2 s while moving, every 1 s otherwise)
  - human debug lines like "[  1.234] FSM -> READY" (not JSON, the backend ignores them)
  - event "validation_requested" when the scripted operator presses Confirm
  - accepts {"type":"validation_result","request_id":N,"result":"valid|invalid|error"}
    (wrong request_id -> blocked = "STALE_RESULT"; no answer in 15 s -> CAMERA_ERROR)

IMPORTANT - what is a GUESS here (not Pair B's real firmware, not checked against the Project 4 PDF):
  - the order of columns, all timings, and when Confirm / Start Over become enabled
  - what happens after "invalid" (we go back to FULL with Start Over enabled)
  - distance_cm is null; interactive target_cm is an illustrative configured offset,
    not a simulated measurement or proof that the hardware moved

It is used in two ways:
  1. by the backend as a "transport" (read_line / write_line), like a serial port
  2. on its own, to look at the messages:   python -m backend.sim_pico
"""

import json
import random
import threading
import time

# Scripted game: the column (1..3) for each of the 9 pieces. Illustrative only.
DEFAULT_PLAN = [1, 1, 2, 3, 2, 3, 1, 2, 3]
VALIDATION_TIMEOUT_S = 15.0     # same as Pair B's VALIDATION_TIMEOUT_MS
WAIT_RESULT = "wait_result"     # special value the game script yields


class SimPico:
    def __init__(self, speed=1.0, plan=None, loop=True, garbage_every=0, seed=None, interactive=False):
        """speed: 1.0 = real time, 50 = fifty times faster (used by tests).
        loop: start a new game after the reset. garbage_every: N>0 = every N-th line is a broken
        JSON line (to test that the backend survives it)."""
        self.speed = float(speed)
        self.interactive = interactive
        self.last_command_id = 0
        self.transition_at = None
        self.plan = list(plan or DEFAULT_PLAN)
        self.loop = loop
        self.garbage_every = garbage_every
        self.rng = random.Random(seed)
        self.t0 = time.monotonic()
        self.boot_id = self.rng.randint(1, 2**31 - 1)   # differs on every "boot"
        self.closed = False
        self.lock = threading.Lock()     # read_line and write_line run in different threads
        self.outbox = []                # lines waiting to be read by the backend
        self.lines_sent = 0
        self.received = []              # every line the backend wrote to us (for tests)
        self.next_request_id = 1
        self.result = None              # result received for the pending request
        self.wait_until = 0.0           # sim time when the script continues
        self.waiting_result = False
        self.last_state_sent = -1e9
        self.s = self._fresh_state()
        self.script = None if interactive else self._game()
        self._send({"type": "hello", "proto": 1, "board": "pico2", "boot_id": self.boot_id,
                    "fw": "SIMULATOR"})
        if interactive:
            self._send_state()
        else:
            self._advance(None)         # run the script up to its first wait

    # ---------------------------------------------------------------- clock
    def now(self):
        """Simulated seconds since start."""
        return (time.monotonic() - self.t0) * self.speed

    # ---------------------------------------------------------------- state
    def _fresh_state(self):
        return {"type": "state", "proto": 1, "boot_id": self.boot_id, "t_ms": 0,
                "phase": "IDLE", "selected_column": 0,
                "counts": [0, 0, 0], "total": 0,
                "col_enabled": [True, True, True],
                "drop_enabled": False, "confirm_enabled": False, "start_over_enabled": False,
                "motion": {"moving": False, "aligned": False, "fault": False,
                           "distance_cm": None, "target_cm": None},
                "drop_gate_open": False, "reset_gate_open": False,
                "pending_request_id": None, "blocked": None, "message": None, "error": None}

    def _set(self, **changes):
        """Change fields, recompute the enable flags (SIM GUESS), send a state message."""
        s = self.s
        s.update(changes)
        idle_like = s["phase"] in ("IDLE", "READY")
        s["col_enabled"] = [idle_like and c < 3 for c in s["counts"]]
        sel = s["selected_column"]
        s["drop_enabled"] = s["phase"] == "READY" and sel in (1, 2, 3) and s["counts"][sel - 1] < 3
        s["confirm_enabled"] = s["phase"] == "FULL"                     # UNCONFIRMED guess
        s["start_over_enabled"] = s["phase"] in ("FULL", "WIN", "CAMERA_ERROR")  # UNCONFIRMED guess
        self._debug("FSM -> %s" % s["phase"])
        self._send_state()

    def _send_state(self):
        self.s["t_ms"] = int(self.now() * 1000)
        self._send(dict(self.s, motion=dict(self.s["motion"])))
        self.last_state_sent = self.now()

    def _send(self, obj):
        self.outbox.append(json.dumps(obj, separators=(",", ":")))
        self._count_line()

    def _debug(self, text):
        self.outbox.append("[%8.3f] %s" % (self.now(), text))
        self._count_line()

    def _count_line(self):
        self.lines_sent += 1
        if self.garbage_every and self.lines_sent % self.garbage_every == 0:
            self.outbox.append('{"type":"state","phase":')   # deliberately broken line

    # ---------------------------------------------------------------- script
    def _game(self):
        """The scripted operator + fake FSM. `yield seconds` waits; `yield WAIT_RESULT` waits
        for validation_result (or the 15 s timeout) and receives the result string."""
        while True:
            self._set(phase="IDLE", message="Simulator: game starts")
            yield 1.0
            for piece, col in enumerate(self.plan, start=1):
                if self.s["selected_column"] != col:
                    # operator pressed the column button -> box moves
                    self.s["motion"].update(moving=True, aligned=False)
                    self._set(phase="MOVING", selected_column=col, message=None)
                    yield 1.5
                    self.s["motion"].update(moving=False, aligned=True)
                    self._set(phase="READY")
                    yield 0.7
                # operator pressed Drop
                self._set(phase="DROP_OPENING", drop_gate_open=True)
                yield 0.3
                self._set(phase="DROP_HOLDING")
                yield 0.4
                self._set(phase="DROP_CLOSING", drop_gate_open=False)
                yield 0.3
                counts = list(self.s["counts"])
                counts[col - 1] += 1
                self._set(phase="READY", counts=counts, total=sum(counts),
                          message="piece %d dropped in column %d" % (piece, col))
                yield 0.8
            self._set(phase="FULL", message="Nine pieces complete")
            yield 2.0
            # operator pressed Confirm -> ask the laptop to check the picture
            rid = self.next_request_id
            self.next_request_id += 1
            self.result = None
            self._set(phase="VALIDATING", pending_request_id=rid, message=None)
            self._send({"type": "event", "name": "validation_requested",
                        "boot_id": self.boot_id, "request_id": rid})
            result = yield WAIT_RESULT
            if result == "valid":
                self._set(phase="WIN", pending_request_id=None, message="You Win!")
                self._send({"type": "event", "name": "win", "boot_id": self.boot_id})
                yield 4.0
            elif result == "invalid":
                # SIM GUESS: back to FULL, the operator may fix pieces / start over
                self._set(phase="FULL", pending_request_id=None, message="Picture does not match")
                yield 3.0
            else:   # "error" or timeout
                self._set(phase="CAMERA_ERROR", pending_request_id=None,
                          error="validation %s" % (result or "timeout"))
                yield 3.0
            # operator pressed Start Over -> reset servo empties the columns
            self._send({"type": "event", "name": "reset_started", "boot_id": self.boot_id})
            self._set(phase="RESET_OPENING", reset_gate_open=True, error=None, message=None)
            yield 0.5
            self._set(phase="RESET_HOLDING")
            yield 1.0
            self._set(phase="RESET_CLOSING", reset_gate_open=False, counts=[0, 0, 0], total=0)
            yield 0.5
            self._send({"type": "event", "name": "reset_complete", "boot_id": self.boot_id})
            if not self.loop:
                self._set(phase="IDLE", message="Simulator: script finished")
                while True:
                    yield 3600.0

    def _advance(self, value):
        """Run the script until its next wait."""
        step = self.script.send(value)
        if step == WAIT_RESULT:
            self.waiting_result = True
            self.wait_until = self.now() + VALIDATION_TIMEOUT_S
        else:
            self.waiting_result = False
            self.wait_until = self.now() + step

    def _poll(self):
        """Move the simulation forward to 'now'."""
        now = self.now()
        if self.interactive:
            if self.transition_at is not None and now >= self.transition_at:
                self.transition_at = None
                phase = self.s["phase"]
                if phase == "MOVING":
                    self.s["motion"].update(moving=False, aligned=True)
                    self._set(phase="READY")
                elif phase == "DROP_OPENING":
                    self._set(phase="DROP_HOLDING")
                    self.transition_at = now + 0.5
                elif phase == "DROP_HOLDING":
                    self._set(phase="DROP_CLOSING", drop_gate_open=False)
                    self.transition_at = now + 0.3
                elif phase == "DROP_CLOSING":
                    counts = list(self.s["counts"])
                    counts[self.s["selected_column"] - 1] += 1
                    self._set(phase="FULL" if sum(counts) == 9 else "READY", counts=counts, total=sum(counts))
                elif phase == "RESET_OPENING":
                    self._set(phase="RESET_HOLDING")
                    self.transition_at = now + 0.6
                elif phase == "RESET_HOLDING":
                    self._set(phase="RESET_CLOSING", reset_gate_open=False)
                    self.transition_at = now + 0.3
                elif phase == "RESET_CLOSING":
                    self.s["motion"].update(aligned=False)
                    self._set(phase="IDLE", selected_column=0, counts=[0, 0, 0], total=0)
            if self.waiting_result:
                if self.result is not None:
                    result, self.result = self.result, None
                    self.waiting_result = False
                    self._set(phase="WIN" if result == "valid" else "RESET_OPENING" if result == "invalid" else "CAMERA_ERROR",
                              pending_request_id=None, reset_gate_open=result == "invalid")
                    if result == "invalid": self.transition_at = now + 0.3
                elif now >= self.wait_until:
                    self.waiting_result = False
                    self._set(phase="CAMERA_ERROR", pending_request_id=None)
            period = 0.2 if self.s["motion"]["moving"] else 1.0
            if now - self.last_state_sent >= period: self._send_state()
            return
        if self.waiting_result:
            if self.result is not None:
                r, self.result = self.result, None
                self._advance(r)
            elif now >= self.wait_until:
                self._advance("timeout")
        elif now >= self.wait_until:
            self._advance(None)
        # heartbeat
        period = 0.2 if self.s["motion"]["moving"] else 1.0
        if now - self.last_state_sent >= period:
            self._send_state()

    # ---------------------------------------------------------------- transport API
    def read_line(self, timeout):
        """Like serial readline(): return the next line, or None after `timeout` real seconds."""
        if self.closed:
            raise ConnectionError("simulator closed")
        deadline = time.monotonic() + timeout
        while True:
            with self.lock:
                if not self.outbox:
                    self._poll()
                if self.outbox:
                    return self.outbox.pop(0)
            if time.monotonic() >= deadline:
                return None
            time.sleep(0.005)

    def write_line(self, line):
        """The laptop sends us a line (only validation_result is understood)."""
        if self.closed:
            raise ConnectionError("simulator closed")
        with self.lock:
            self._handle_input(line)

    def _handle_input(self, line):
        self.received.append(line)
        try:
            msg = json.loads(line)
        except ValueError:
            self._debug("ignored non-JSON input")
            return
        if not isinstance(msg, dict) or msg.get("type") != "validation_result":
            if self.interactive and isinstance(msg, dict) and msg.get("type") == "control":
                self._control(msg)
                return
            self._debug("ignored unknown command")
            return
        result = msg.get("result")
        if result not in ("valid", "invalid", "error"):
            result = "error"            # protocol: anything else counts as error
        if self.waiting_result and msg.get("request_id") == self.s["pending_request_id"]:
            self.result = result
        else:
            self._set(blocked="STALE_RESULT")
            self.s["blocked"] = None

    def _control(self, msg):
        action = msg.get("action")
        command_id = msg.get("command_id")
        reason = "NONE"
        if msg.get("boot_id") != self.boot_id: reason = "STALE_BOOT"
        elif not isinstance(command_id, int) or command_id <= self.last_command_id: reason = "DUPLICATE"
        else:
            self.last_command_id = command_id
            flags = self.s["col_enabled"] + [self.s["drop_enabled"], self.s["confirm_enabled"], self.s["start_over_enabled"]]
            names = ("column_1", "column_2", "column_3", "drop", "confirm", "start_over")
            if action not in names: reason = "INVALID"
            elif not flags[names.index(action)]: reason = "BUSY"
            elif action.startswith("column_"):
                col = int(action[-1])
                if col != self.s["selected_column"] or not self.s["motion"]["aligned"]:
                    # Protocol target_cm is relative to HOME; these mirror the
                    # firmware's persisted absolute echoes 2.90/9.90/16.20 cm.
                    self.s["motion"].update(moving=True, aligned=False, target_cm={1: 0.60, 2: 7.60, 3: 13.90}[col])
                    self._set(phase="MOVING", selected_column=col)
                    self.transition_at = self.now() + 0.3
            elif action == "drop":
                self._set(phase="DROP_OPENING", drop_gate_open=True)
                self.transition_at = self.now() + 0.3
            elif action == "confirm":
                rid = self.next_request_id; self.next_request_id += 1
                self._set(phase="VALIDATING", pending_request_id=rid)
                self.waiting_result = True; self.wait_until = self.now() + VALIDATION_TIMEOUT_S
                self._send({"type": "event", "name": "validation_requested", "boot_id": self.boot_id, "request_id": rid})
            elif action == "start_over":
                self._set(phase="RESET_OPENING", reset_gate_open=True)
                self.transition_at = self.now() + 0.3
        self._send({"type": "control_ack", "proto": 1, "boot_id": self.boot_id,
                    "command_id": command_id, "action": action, "accepted": reason == "NONE",
                    "reason": reason, "phase": self.s["phase"],
                    "selected_column": self.s["selected_column"], "counts": list(self.s["counts"]),
                    "total": self.s["total"]})

    def close(self):
        self.closed = True


def main():
    import argparse
    p = argparse.ArgumentParser(description="Print the simulator's messages (no backend needed).")
    p.add_argument("--speed", type=float, default=1.0, help="1 = real time, 10 = ten times faster")
    p.add_argument("--seconds", type=float, default=30.0, help="how long to run (real seconds)")
    args = p.parse_args()
    sim = SimPico(speed=args.speed)
    end = time.monotonic() + args.seconds
    print("SIMULATOR (fake Pico). Nobody answers validation here, so it will time out -> CAMERA_ERROR.")
    while time.monotonic() < end:
        line = sim.read_line(0.5)
        if line:
            print(line)


if __name__ == "__main__":
    main()
