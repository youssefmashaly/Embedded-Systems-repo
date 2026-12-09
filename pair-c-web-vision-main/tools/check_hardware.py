r"""
check_hardware.py - "is the real hardware connected and working?" report for the laptop side.

    python -m tools.check_hardware                 # find the Pico automatically, listen 8 s, test the camera
    python -m tools.check_hardware --port COM5     # use this port
    python -m tools.check_hardware --no-camera     # skip the camera check
    python -m tools.check_hardware --listen 15     # listen longer (seconds)
    python -m tools.check_hardware --pico-listen 0.0.0.0:5005   # also: is the Wi-Fi TCP listener reachable?

It only LISTENS to what the Pico sends and opens the camera once. It sends nothing to the Pico, moves nothing.
Every line of the report is PASS, FAIL or NOT VERIFIED, backed by what was actually received. It cannot prove that
the motor, servos or ultrasonic sensor work: it shows what the Pico REPORTS about them (e.g. a distance number).
Close the VS Code Serial Monitor first (only one program can use the COM port).
"""
import argparse
import sys
import time

from backend.state import check_state, parse_line

PASS, FAIL, NV = "PASS", "FAIL", "NOT VERIFIED"


def analyze_lines(lines):
    """Pure function (testable without hardware): list of raw text lines -> list of (status, check, detail)."""
    hello, states, malformed, debug = None, [], [], 0
    bad_state = []
    for line in lines:
        kind, val = parse_line(line)
        if kind == "malformed":
            malformed.append(val)
        elif kind == "debug":
            debug += 1
        elif kind == "json":
            if val["type"] == "hello" and hello is None:
                hello = val
            elif val["type"] == "state":
                err = check_state(val)
                (bad_state if err else states).append(err or val)
    out = []
    if not lines:
        out.append((FAIL, "Data from the Pico", "port opened but not one line arrived (wrong port? firmware not running?)"))
        return out
    out.append((PASS, "Data from the Pico", "%d lines received" % len(lines)))
    if hello:
        out.append((PASS, "hello message", "board=%s fw=%s proto=%s" % (hello.get("board"), hello.get("fw"), hello.get("proto"))))
    else:
        out.append((FAIL, "hello message", "no hello seen (the Pico sends it at boot: press its reset button and run again)"))
    if states:
        out.append((PASS, "state messages", "%d valid, latest phase=%s" % (len(states), states[-1].get("phase"))))
    else:
        out.append((FAIL, "state messages", "none valid" + ("; first problem: %s" % bad_state[0] if bad_state else "")))
    if bad_state:
        out.append((FAIL, "state fields", "%d state messages broke the protocol: %s" % (len(bad_state), bad_state[0])))
    out.append((PASS if not malformed else FAIL, "Malformed lines",
                "none" if not malformed else "%d (first: %s)" % (len(malformed), malformed[0])))
    if states:
        last = states[-1]
        m = last.get("motion") if isinstance(last.get("motion"), dict) else {}
        dist = m.get("distance_cm")
        out.append((PASS if isinstance(dist, (int, float)) else NV, "Ultrasonic distance reported",
                    "%.1f cm (a number is arriving; whether it is correct needs a ruler)" % dist
                    if isinstance(dist, (int, float)) else "distance_cm is null/missing in the latest state"))
        out.append((FAIL if m.get("fault") is True else PASS, "Motor fault flag",
                    "Pico reports a FAULT: %s" % last.get("error") if m.get("fault") is True else "no fault reported"))
        for key, label in (("drop_gate_open", "Drop gate state"), ("reset_gate_open", "Reset gate state")):
            v = last.get(key)
            out.append((PASS if isinstance(v, bool) else NV, label + " reported",
                        ("open" if v else "closed") if isinstance(v, bool) else "missing (older firmware?)"))
    out.append((NV, "Motor / servos / buzzer / buttons actually working",
                "needs a person: press the physical buttons and watch the machine while the dashboard is open"))
    return out


def listen(port, baud, seconds):
    import serial
    lines = []
    ser = serial.Serial(port, baud, timeout=0.2)
    try:
        end = time.time() + seconds
        while time.time() < end:
            raw = ser.readline()
            if raw:
                lines.append(raw.decode("utf-8", errors="replace"))
    finally:
        ser.close()
    return lines


def check_camera(index, warmup):
    try:
        from vision.camera import CameraError, capture_frame
        frame = capture_frame(index, warmup)
    except Exception as e:                        # CameraError, ImportError (no OpenCV), ...
        return (FAIL, "Camera %d" % index, str(e))
    return (PASS, "Camera %d" % index, "%dx%d picture, average brightness %d/255 (framing of the board not checked)"
            % (frame.shape[1], frame.shape[0], int(frame.mean())))


def check_tcp_listener(spec, timeout_s=2.0):
    """(status, check, detail) for the Wi-Fi camera listener (backend --pico-listen HOST:PORT).
    Only opens and closes a TCP connection from this laptop: it proves the backend is listening, not that
    the Pico can reach it (firewall / client isolation on the Wi-Fi are checked by the Pico's 'wifi test')."""
    from backend.pico_listener import check_listener_reachable, parse_listen
    try:
        host, port = parse_listen(spec)
    except ValueError as e:
        return (FAIL, "Wi-Fi camera listener", "--pico-listen %s: %s" % (spec, e))
    ok, detail = check_listener_reachable(host, port, timeout_s)
    if ok:
        detail += " (from this laptop; the Pico side: run 'wifi test' on its console)"
    return (PASS if ok else FAIL, "Wi-Fi camera listener", detail)


def main():
    ap = argparse.ArgumentParser(description="Hardware connection report (listen-only).")
    ap.add_argument("--port", default="auto", help="COM port or 'auto' (default)")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--listen", type=float, default=8.0, help="seconds to listen (default 8)")
    ap.add_argument("--camera", type=int, default=0)
    ap.add_argument("--warmup", type=int, default=30)
    ap.add_argument("--no-camera", action="store_true")
    ap.add_argument("--pico-listen", metavar="HOST:PORT",
                    help="also check that the backend's Wi-Fi listener accepts connections, e.g. 0.0.0.0:5005")
    args = ap.parse_args()

    from backend.ports import find_pico_port, list_serial_ports
    rows = []
    ports = list_serial_ports()
    print("Serial ports seen: " + (", ".join("%s (%s)" % (p[0], p[1] or "?") for p in ports) or "none"))
    port = args.port
    if port.lower() == "auto":
        port, why = find_pico_port()
        rows.append((PASS if port else FAIL, "Pico USB port", why))
    if port:
        print("Listening on %s for %.0f s ..." % (port, args.listen))
        try:
            rows += analyze_lines(listen(port, args.baud, args.listen))
        except Exception as e:
            rows.append((FAIL, "Open %s" % port, "%s (port busy? close the Serial Monitor / other dashboard)" % e))
    if not args.no_camera:
        rows.append(check_camera(args.camera, args.warmup))
    if args.pico_listen:
        rows.append(check_tcp_listener(args.pico_listen))
    else:
        rows.append((NV, "Wi-Fi camera listener", "not checked (add --pico-listen HOST:PORT)"))

    print("\n%-13s %-48s %s" % ("RESULT", "CHECK", "DETAIL"))
    for status, name, detail in rows:
        print("%-13s %-48s %s" % (status, name, detail))
    fails = sum(1 for r in rows if r[0] == FAIL)
    print("\n%d FAIL, %d PASS, %d NOT VERIFIED" % (fails, sum(r[0] == PASS for r in rows), sum(r[0] == NV for r in rows)))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
