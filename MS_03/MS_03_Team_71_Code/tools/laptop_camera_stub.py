#!/usr/bin/env python3
"""
laptop_camera_stub.py - Team 71 MS3: a TEST STUB for the Pico W camera link (docs/WIFI_CAMERA_PROTOCOL.md).

It is a TCP server that the Pico connects to. When the Pico sends `validation_requested` the stub answers
according to the CURRENT MODE, chosen by you. IT DOES NOT LOOK AT ANY PICTURE AND VALIDATES NOTHING:
`valid` here only means "the stub was told to say valid". Use it to test the link, the timeouts, the stale-id
filter and the error paths of the firmware without the real camera software.

Modes (type one at the prompt while it runs, or pass --mode):
  valid       answer {"result":"valid"}
  invalid     answer {"result":"invalid"} with an example reason and wrong_cells
  error       answer {"result":"error"}
  delayed     answer valid after --delay seconds (default 20 s > the Pico's 15 s timeout -> CAMERA_ERROR)
  no-answer   read the request and never answer
  stale-id    answer valid with request_id - 1 and a foreign session_id (the Pico must ignore both)
  garbage     send a non-JSON line, a broken JSON line and an oversize line, then nothing
  close       close the connection as soon as a request arrives (Pico: link lost -> CAMERA_ERROR)

Usage:
  python tools/laptop_camera_stub.py --port 5005 --mode valid
  python tools/laptop_camera_stub.py --self-test        (runs a fake Pico client against every mode)
Standard library only. Stop with Ctrl+C.
"""
import argparse
import json
import socket
import sys
import threading
import time

MODES = ["valid", "invalid", "error", "delayed", "no-answer", "stale-id", "garbage", "close"]
LINE_MAX = 512


class Stub:
    def __init__(self, port, mode, delay, quiet=False):
        self.port = port
        self.mode = mode
        self.delay = delay
        self.quiet = quiet
        self.answered = set()          # (boot_id, request_id) already answered: answer once only
        self.lock = threading.Lock()
        self.srv = None
        self.running = True

    def log(self, *a):
        if not self.quiet:
            print("[stub]", *a, flush=True)

    def answer(self, req):
        rid = req.get("request_id")
        sid = req.get("session_id")
        mode = self.mode
        if mode == "valid":
            return [{"type": "validation_result", "request_id": rid, "session_id": sid, "result": "valid",
                     "reason": "stub: told to say valid (no image checked)"}]
        if mode == "invalid":
            return [{"type": "validation_result", "request_id": rid, "session_id": sid, "result": "invalid",
                     "reason": "stub: told to say invalid", "wrong_cells": [4, 7]}]
        if mode == "error":
            return [{"type": "validation_result", "request_id": rid, "session_id": sid, "result": "error",
                     "reason": "stub: told to say error"}]
        if mode == "stale-id":
            return [{"type": "validation_result", "request_id": max(0, (rid or 1) - 1), "session_id": sid,
                     "result": "valid", "reason": "stub: stale request id"},
                    {"type": "validation_result", "request_id": rid, "session_id": (sid or 0) + 1,
                     "result": "valid", "reason": "stub: foreign session"}]
        return []

    def handle(self, conn, addr):
        self.log(f"Pico connected from {addr[0]}:{addr[1]}")
        conn.settimeout(1.0)
        buf = b""
        try:
            while self.running:
                try:
                    data = conn.recv(1024)
                except socket.timeout:
                    continue
                if not data:
                    self.log("Pico closed the connection")
                    return
                buf += data
                while b"\n" in buf:
                    raw, buf = buf.split(b"\n", 1)
                    line = raw.decode("utf-8", "replace").strip()
                    if not line:
                        continue
                    if len(raw) > LINE_MAX:
                        self.log("dropped oversize line from Pico")
                        continue
                    try:
                        msg = json.loads(line)
                    except ValueError:
                        self.log("non-JSON line from Pico:", line[:80])
                        continue
                    if msg.get("type") == "hello":
                        self.log(f"hello: board={msg.get('board')} boot_id={msg.get('boot_id')}")
                        continue
                    if msg.get("type") == "event" and msg.get("name") == "validation_requested":
                        if not self.on_request(conn, msg):
                            return
                        continue
                    self.log("ignored message:", line[:80])
        except OSError as e:
            self.log("connection error:", e)
        finally:
            conn.close()

    def on_request(self, conn, req):
        key = (req.get("boot_id"), req.get("request_id"))
        mode = self.mode
        self.log(f"validation_requested request_id={req.get('request_id')} session_id={req.get('session_id')} "
                 f"-> mode '{mode}'")
        with self.lock:
            if key in self.answered and mode not in ("stale-id",):
                self.log("already answered this request_id for this boot: not answering twice")
                return True
            self.answered.add(key)
        if mode == "close":
            self.log("closing the connection (mode close)")
            conn.close()
            return False
        if mode == "no-answer":
            return True
        if mode == "garbage":
            conn.sendall(b"this is not json\n")
            conn.sendall(b'{"type":"validation_result","request_id":\n')
            conn.sendall(b"{" + b"x" * (LINE_MAX + 100) + b"}\n")
            return True
        if mode == "delayed":
            def later():
                time.sleep(self.delay)
                saved, self.mode = self.mode, "valid"
                try:
                    for m in self.answer(req):
                        conn.sendall((json.dumps(m, separators=(",", ":")) + "\n").encode())
                    self.log(f"delayed answer sent after {self.delay}s")
                except OSError:
                    self.log("delayed answer could not be sent (connection gone)")
                finally:
                    self.mode = saved
            threading.Thread(target=later, daemon=True).start()
            return True
        for m in self.answer(req):
            conn.sendall((json.dumps(m, separators=(",", ":")) + "\n").encode())
        return True

    def serve(self):
        self.srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.srv.bind(("0.0.0.0", self.port))
        self.srv.listen(1)
        self.srv.settimeout(0.5)
        self.log(f"listening on TCP port {self.port}, mode '{self.mode}'. THIS STUB DOES NOT CHECK ANY PICTURE.")
        while self.running:
            try:
                conn, addr = self.srv.accept()
            except socket.timeout:
                continue
            except OSError:
                break
            threading.Thread(target=self.handle, args=(conn, addr), daemon=True).start()

    def stop(self):
        self.running = False
        if self.srv:
            self.srv.close()


# ---------------- self-test: a fake Pico client against every mode ----------------
def fake_pico(port, mode, request_id, session=4242, wait=1.0):
    s = socket.create_connection(("127.0.0.1", port), timeout=2)
    s.sendall(b'{"type":"hello","proto":1,"board":"pico_w","boot_id":4242}\n')
    s.sendall(json.dumps({"type": "event", "name": "validation_requested", "boot_id": session,
                          "session_id": session, "request_id": request_id}).encode() + b"\n")
    s.settimeout(wait)
    data = b""
    try:
        while True:
            d = s.recv(4096)
            if not d:
                break
            data += d
    except socket.timeout:
        pass
    s.close()
    return [l for l in data.decode("utf-8", "replace").split("\n") if l]


def self_test():
    port = 50555
    stub = Stub(port, "valid", delay=0.3, quiet=True)
    t = threading.Thread(target=stub.serve, daemon=True)
    t.start()
    time.sleep(0.3)
    ok = True

    def check(cond, what):
        nonlocal ok
        print(("PASS " if cond else "FAIL ") + what)
        ok &= bool(cond)

    rid = 1
    for mode in MODES:
        stub.mode = mode
        lines = fake_pico(port, mode, rid)
        msgs = []
        for l in lines:
            try:
                msgs.append(json.loads(l))
            except ValueError:
                msgs.append(None)
        if mode in ("valid", "invalid", "error"):
            check(len(msgs) == 1 and msgs[0]["result"] == mode and msgs[0]["request_id"] == rid
                  and msgs[0]["session_id"] == 4242, f"{mode}: one answer, same request/session id")
        elif mode == "delayed":
            check(len(msgs) == 1 and msgs[0]["result"] == "valid", "delayed: answer arrives after the delay")
        elif mode == "no-answer":
            check(len(msgs) == 0, "no-answer: nothing sent")
        elif mode == "stale-id":
            check(len(msgs) == 2 and msgs[0]["request_id"] == rid - 1 and msgs[1]["session_id"] != 4242,
                  "stale-id: wrong request id + foreign session")
        elif mode == "garbage":
            check(len(lines) == 3 and msgs[0] is None and msgs[1] is None and len(lines[2]) > LINE_MAX,
                  "garbage: non-JSON, broken JSON and oversize lines")
        elif mode == "close":
            check(len(msgs) == 0, "close: connection closed without an answer")
        rid += 1
    stub.mode = "valid"
    first = fake_pico(port, "valid", 99)
    again = fake_pico(port, "valid", 99)
    check(len(first) == 1 and len(again) == 0, "same boot_id + request_id answered only once")
    stub.stop()
    print("SELF-TEST", "PASSED" if ok else "FAILED", "(tests the stub only; says nothing about the Pico or vision)")
    return 0 if ok else 1


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", type=int, default=5005)
    ap.add_argument("--mode", choices=MODES, default="valid")
    ap.add_argument("--delay", type=float, default=20.0, help="seconds for mode 'delayed'")
    ap.add_argument("--self-test", action="store_true")
    a = ap.parse_args()
    if a.self_test:
        return self_test()
    stub = Stub(a.port, a.mode, a.delay)
    threading.Thread(target=stub.serve, daemon=True).start()
    print("Type a mode and Enter to switch:", ", ".join(MODES), "| quit", flush=True)
    try:
        for line in sys.stdin:
            m = line.strip()
            if m in ("quit", "exit"):
                break
            if m in MODES:
                stub.mode = m
                print(f"[stub] mode -> {m}", flush=True)
            elif m:
                print(f"[stub] unknown mode '{m}'", flush=True)
    except KeyboardInterrupt:
        pass
    stub.stop()
    return 0


if __name__ == "__main__":
    sys.exit(main())
