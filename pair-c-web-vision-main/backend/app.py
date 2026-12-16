"""
app.py - the laptop web server (FastAPI).

Start it (from the project folder, venv active):
    python -m backend.app                 -> uses the SIMULATOR (default)
    python -m backend.app --port COM5     -> uses the real Pico on COM5 (close VS Code Serial Monitor first!)
    add --pico-listen 0.0.0.0:5005        -> ALSO accept the Pico W over Wi-Fi (TCP) for camera checks
                                             (backend/pico_listener.py; same validator, one check per request)

What it serves:
    GET  /             -> the web pages (frontend/: access code, Welcome/Start, dashboard)
    GET  /api/auth     -> {"configured", "logged_in", "source"}  (no machine data)
    POST /api/login    -> {"code": "..."}; checks the access code ON THE SERVER, sets a session cookie
    POST /api/logout   -> forgets the session
    GET  /api/state    -> the latest snapshot as JSON            (needs login)
    POST /api/control  -> one logical game button request         (needs login)
    POST /api/hardware-test -> allowlisted buzzer/drop/status bench command (needs login)
    WS   /ws           -> full snapshot at once on connect, then on every change   (needs login)

Access code: environment variable PAIRC_ACCESS_CODE, or the first line of access_code.local.txt
in the project folder (that file is in .gitignore). There is NO default code. If none is set,
every login is refused and the page explains how to set one.

Browser WebSocket input is ignored; POST /api/control is the sole game-control route.
Refreshing or reconnecting never sends a command by itself.
"""

import argparse
import asyncio
import hmac
import mimetypes
import os
import secrets
import re
import time
from contextlib import asynccontextmanager
from pathlib import Path

from fastapi import FastAPI, Request, WebSocket, WebSocketDisconnect
from fastapi.responses import JSONResponse
from fastapi.staticfiles import StaticFiles

from backend.pico_bridge import PicoBridge, SerialTransport, WifiInboundServer, no_vision_validator, CONTROL_ACTIONS, HARDWARE_TEST_COMMANDS
from backend.pico_listener import PicoListener, SharedValidator, parse_listen
from backend.sim_pico import SimPico
from backend.state import MachineStore

PROJECT_DIR = Path(__file__).resolve().parent.parent
CAMERA_PROFILE = "camera"   # region profile of the live camera (vision_config.json regions -> camera)
FRONTEND_DIR = PROJECT_DIR / "frontend"
mimetypes.add_type("font/woff2", ".woff2")  # Windows may otherwise serve the bundled font as octet-stream.
ACCESS_CODE_ENV = "PAIRC_ACCESS_CODE"
ACCESS_CODE_FILE = PROJECT_DIR / "access_code.local.txt"     # listed in .gitignore
SESSION_COOKIE = "pairc_session"
WRONG_CODE_DELAY_S = 0.5            # small pause after a wrong code, to slow down guessing
WS_CLOSE_NOT_LOGGED_IN = 4401       # WebSocket close code the page understands as "log in again"


class WindowsSafeStaticFiles(StaticFiles):
    """Treat URL paths that cannot name Windows files as missing static assets.

    Starlette's StaticFiles handles missing files, but Windows os.stat raises
    WinError 123 for paths such as '**'. Keep Starlette's normal containment,
    index.html, MIME and 404 behavior for all valid paths.
    """

    def lookup_path(self, path):
        if any(ch in path for ch in '<>:"|?*') or any(ord(ch) < 32 for ch in path):
            return "", None
        return super().lookup_path(path)


def load_access_code(env=None, path=ACCESS_CODE_FILE):
    """Return the configured access code, or None if the team has not set one.
    The environment variable wins over the file. We never invent a default."""
    env = os.environ if env is None else env
    code = (env.get(ACCESS_CODE_ENV) or "").strip()
    if code:
        return code
    try:
        # utf-8-sig: also works if the file was saved by PowerShell / Notepad with a BOM
        lines = Path(path).read_text(encoding="utf-8-sig").splitlines()
        code = lines[0].strip() if lines else ""
    except OSError:
        code = ""
    return code or None


class CameraValidator:
    """Phase 4: the validator used on every validation_requested.
    Default check: opens the camera for each request and runs vision/puzzle_validator.py: 3 fresh frames per
    attempt, median, up to 3 retries within 8 s -> valid / invalid (+ wrong cells) / error. With the live camera
    (main(), backend/camera_watch.py) the check is CameraWatch.check: same rules, only pictures taken after the request.
    Thresholds today = "provisional_cards" (NOT VERIFIED on real photos; every reason says so).
    Saves the last frame + a JSON record (per-cell scores) in logs/. Any failure gives "error", never "valid".
    The bridge adds the 10 s deadline."""

    def __init__(self, camera_index=0, warmup=30, logs_dir=None, check=None):
        self.camera_index = camera_index
        self.warmup = warmup
        self.logs_dir = Path(logs_dir) if logs_dir else PROJECT_DIR / "logs"     # logs/ is in .gitignore
        self._real_camera = check is None
        if check is None:
            from vision.puzzle_validator import validate_from_camera
            check = validate_from_camera
        self.check = check                       # check(camera_index, warmup) -> (result dict, frame or None)
        self.boot_id_source = lambda: None       # create_app() points this at the store's boot_id

    @staticmethod
    def profile_size(profile=CAMERA_PROFILE):
        """(width, height) of the clicked region profile for the live camera, or None if it is not picked yet.
        Read at every check, so a profile picked while the server runs is used at once."""
        try:
            from vision.segmentation import load_config
            size = ((load_config().get("regions") or {}).get(profile) or {}).get("image_size")
            return (int(size[0]), int(size[1])) if size else None
        except Exception:
            return None

    def __call__(self, request_id):
        boot_id = self.boot_id_source()
        try:
            size = self.profile_size() if self._real_camera else None
            if size:   # ask the camera for the profile's size; a frame of another size is still refused
                out, frame = self.check(self.camera_index, self.warmup, width=size[0], height=size[1])
            else:
                out, frame = self.check(self.camera_index, self.warmup)
        except Exception as e:
            out, frame = {"result": "error", "reason": "validator crashed: %s" % e}, None
        if not isinstance(out, dict):
            out = {"result": "error", "reason": "validator returned no result"}
        self._log(request_id, boot_id, out, frame)
        return {"result": out.get("result", "error"), "reason": out.get("reason", ""),
                "wrong_cells": list(out.get("wrong_cells") or [])}

    def _log(self, request_id, boot_id, out, frame):
        """Save logs/<time>_boot<id>_req<id>.jpg + .json. Logging problems never break the validation."""
        try:
            from datetime import datetime
            import json
            self.logs_dir.mkdir(parents=True, exist_ok=True)
            now = datetime.now()
            base = "%s_boot%s_req%s" % (now.strftime("%Y%m%d_%H%M%S"), boot_id, request_id)
            frame_file = None
            if frame is not None:
                import cv2
                frame_file = base + ".jpg"
                cv2.imwrite(str(self.logs_dir / frame_file), frame)
            record = {"time": now.isoformat(timespec="seconds"), "boot_id": boot_id,
                      "request_id": request_id, "camera_index": self.camera_index,
                      "result": out.get("result"), "reason": out.get("reason"),
                      "wrong_cells": out.get("wrong_cells") or [], "mirrored": out.get("mirrored"), "frame_file": frame_file,
                      "analysis": out.get("analysis")}          # scores, brightness, markers...
            (self.logs_dir / (base + ".json")).write_text(json.dumps(record, indent=2), encoding="utf-8")
        except Exception:
            pass


def create_app(open_transport, source, validator=no_vision_validator, access_code=None,
               link_name=None, log=None, pico_listen=None, transport_kind=None, wifi_server=None, camera_watch=None):
    """Build the app. open_transport() makes a new SerialTransport / SimPico (or a test fake).
    validator: no_vision_validator (always error) or a CameraValidator (Phase 4).
    access_code: the team's code (None = not configured -> every login is refused).
    link_name: "COM5" / "simulator", used in the connection messages. log: e.g. print (terminal).
    pico_listen: None, or (host, port) to also run the Wi-Fi TCP listener (R3). Then the validator is
    shared, so a request that arrives on USB AND Wi-Fi is checked once.
    camera_watch: None, or a CameraWatch (started / stopped with the server; live camera state on the dashboard)."""
    vision_disabled = validator is no_vision_validator
    listener = None
    if pico_listen is not None:
        if not isinstance(validator, SharedValidator):
            validator = SharedValidator(validator)
        listener = PicoListener(validator, pico_listen[0], pico_listen[1], log=log)
    store = MachineStore(source)
    if transport_kind is not None:
        store.transport_kind = transport_kind
    store.camera_readiness = "DISABLED" if vision_disabled else "NOT_VERIFIED"
    if camera_watch is not None:
        store.vision_source = camera_watch.snapshot
    if hasattr(validator, "boot_id_source"):
        validator.boot_id_source = lambda: store.boot_id      # for the log file names
    clients = set()                     # open WebSockets
    sessions = set()                    # session tokens of logged-in browsers (memory only)
    control_requests = {}               # (session, client request id) -> task; no duplicate POST executes twice
    hardware_requests = {}              # same idempotence rule for the three fixed bench operations

    def is_logged_in(cookies):
        token = cookies.get(SESSION_COOKIE)
        return access_code is not None and token is not None and token in sessions

    def broadcast():
        snap = store.snapshot(time.monotonic())
        for ws in list(clients):
            asyncio.ensure_future(_send(ws, snap))

    async def _send(ws, snap):
        try:
            await ws.send_json(snap)
        except Exception:
            clients.discard(ws)          # browser closed the tab: forget it

    bridge = PicoBridge(store, open_transport, validator=validator, on_change=broadcast,
                        link_name=link_name or ("simulator" if source == "sim" else "the Pico"), log=log,
                        subscribe_telemetry=(source == "pico"))

    @asynccontextmanager
    async def lifespan(app):
        task = asyncio.ensure_future(bridge.run())
        if listener is not None:
            await listener.start()
        ticker = None
        if camera_watch is not None:
            loop = asyncio.get_running_loop()

            def seen():                      # called from a camera thread after every measured picture
                try:
                    loop.call_soon_threadsafe(broadcast)
                except RuntimeError:
                    pass                     # the server is closing

            async def tick():                # a hanging camera sends nothing: the page must still show it
                while True:
                    await asyncio.sleep(1.0)
                    broadcast()
            camera_watch.on_change = seen
            camera_watch.start()
            ticker = asyncio.ensure_future(tick())
        yield
        if camera_watch is not None:
            ticker.cancel()
            await asyncio.to_thread(camera_watch.stop)
        if listener is not None:
            await listener.stop()
        bridge.stop()
        if wifi_server is not None:
            wifi_server.close()
        task.cancel()

    app = FastAPI(title="Pair C dashboard backend", lifespan=lifespan)
    app.state.store = store
    app.state.bridge = bridge
    app.state.listener = listener

    @app.middleware("http")
    async def no_cache(request, call_next):
        # The browser must never show a cached (old) page or machine state.
        response = await call_next(request)
        response.headers["Cache-Control"] = "no-store"
        return response

    # ------------------------------------------------------------ access code
    @app.get("/api/auth")
    def auth_status(request: Request):
        # Only says IF a code is set, never WHAT it is.
        return {"configured": access_code is not None,
                "logged_in": is_logged_in(request.cookies),
                "source": source}

    @app.post("/api/login")
    async def login(request: Request):
        if access_code is None:
            return JSONResponse({"ok": False, "error": "access code not configured"}, status_code=503)
        try:
            body = await request.json()
        except Exception:
            body = None
        code = body.get("code") if isinstance(body, dict) else None
        # compare_digest: compares in constant time (does not leak how many characters were right)
        if not isinstance(code, str) or not hmac.compare_digest(code.encode("utf-8"),
                                                                access_code.encode("utf-8")):
            await asyncio.sleep(WRONG_CODE_DELAY_S)
            return JSONResponse({"ok": False, "error": "wrong access code"}, status_code=401)
        token = secrets.token_urlsafe(32)
        sessions.add(token)
        response = JSONResponse({"ok": True})
        # httponly: page JavaScript cannot read the cookie. samesite: other sites cannot use it.
        response.set_cookie(SESSION_COOKIE, token, httponly=True, samesite="strict")
        return response

    @app.post("/api/logout")
    def logout(request: Request):
        sessions.discard(request.cookies.get(SESSION_COOKIE))
        response = JSONResponse({"ok": True})
        response.delete_cookie(SESSION_COOKIE)
        return response

    # ------------------------------------------------------------ machine data (read-only)
    @app.get("/api/state")
    def get_state(request: Request):
        if not is_logged_in(request.cookies):
            return JSONResponse({"error": "not logged in"}, status_code=401)
        return store.snapshot(time.monotonic())

    @app.post("/api/control")
    async def control(request: Request):
        token = request.cookies.get(SESSION_COOKIE)
        if not is_logged_in(request.cookies):
            return JSONResponse({"accepted": False, "reason": "NOT_LOGGED_IN"}, status_code=401)
        origin = request.headers.get("origin")
        if origin and origin != str(request.base_url).rstrip("/"):
            return JSONResponse({"accepted": False, "reason": "BAD_ORIGIN"}, status_code=403)
        try:
            body = await request.json()
        except Exception:
            body = None
        action = body.get("action") if isinstance(body, dict) else None
        client_id = body.get("request_id") if isinstance(body, dict) else None
        if action not in CONTROL_ACTIONS or not isinstance(client_id, str) or not re.fullmatch(r"[a-f0-9-]{36}", client_id):
            return JSONResponse({"accepted": False, "reason": "INVALID_REQUEST"}, status_code=400)
        key = (token, client_id)
        if key in control_requests:
            saved_action, task = control_requests[key]
            if saved_action != action:
                return JSONResponse({"accepted": False, "reason": "REQUEST_ID_REUSED"}, status_code=409)
        else:
            if len(control_requests) >= 4096:
                return JSONResponse({"accepted": False, "reason": "REQUEST_CAPACITY"}, status_code=503)
            task = asyncio.create_task(bridge.control(action))
            control_requests[key] = (action, task)
        result = await asyncio.shield(task)
        return JSONResponse(dict(result, request_id=client_id))

    @app.post("/api/hardware-test")
    async def hardware_test(request: Request):
        if not is_logged_in(request.cookies):
            return JSONResponse({"accepted": False, "reason": "NOT_LOGGED_IN"}, status_code=401)
        origin = request.headers.get("origin")
        if origin and origin != str(request.base_url).rstrip("/"):
            return JSONResponse({"accepted": False, "reason": "BAD_ORIGIN"}, status_code=403)
        try:
            body = await request.json()
        except Exception:
            body = None
        action = body.get("action") if isinstance(body, dict) else None
        confirmed_unloaded = body.get("confirmed_unloaded") if isinstance(body, dict) else False
        confirmed_no_movement = body.get("confirmed_no_movement") if isinstance(body, dict) else False
        confirmed_manual = body.get("confirmed_manual") if isinstance(body, dict) else False
        confirmed_reset = body.get("confirmed_reset") if isinstance(body, dict) else False
        strength = body.get("strength", 1) if isinstance(body, dict) else 1
        client_id = body.get("request_id") if isinstance(body, dict) else None
        if action not in HARDWARE_TEST_COMMANDS or not isinstance(client_id, str) or not re.fullmatch(r"[a-f0-9-]{36}", client_id):
            return JSONResponse({"accepted": False, "reason": "INVALID_REQUEST"}, status_code=400)
        token = request.cookies.get(SESSION_COOKIE)
        key = (token, client_id)
        if key in hardware_requests:
            saved_action, task = hardware_requests[key]
            if saved_action != (action, strength):
                return JSONResponse({"accepted": False, "reason": "REQUEST_ID_REUSED"}, status_code=409)
        else:
            if len(hardware_requests) >= 4096:
                return JSONResponse({"accepted": False, "reason": "REQUEST_CAPACITY"}, status_code=503)
            task = asyncio.create_task(bridge.hardware_test(action, confirmed_unloaded=confirmed_unloaded,
                                                            strength=strength, confirmed_no_movement=confirmed_no_movement,
                                                            confirmed_manual=confirmed_manual,
                                                            confirmed_reset=confirmed_reset))
            hardware_requests[key] = ((action, strength), task)
        result = await asyncio.shield(task)
        return JSONResponse(dict(result, request_id=client_id))

    @app.websocket("/ws")
    async def ws_endpoint(ws: WebSocket):
        await ws.accept()
        if not is_logged_in(ws.cookies):
            await ws.close(code=WS_CLOSE_NOT_LOGGED_IN)
            return
        clients.add(ws)
        await ws.send_json(store.snapshot(time.monotonic()))   # full state at once
        try:
            while True:
                await ws.receive_text()   # read and IGNORE: the browser only displays
        except WebSocketDisconnect:
            pass
        finally:
            clients.discard(ws)
            phase = ((store.state or {}).get("reset_test") or {}).get("phase")
            if source == "pico" and not clients and phase in ("STARTED", "OPENING", "OPEN", "HOLDING", "CLOSING"):
                # Last authenticated dashboard disappeared: request the existing priority
                # GP14 STOP. A USB unplug is also caught independently by the Pico task.
                await bridge.hardware_test("reset_stop")

    # The web pages. Mounted LAST so the /api and /ws routes above win.
    app.mount("/", WindowsSafeStaticFiles(directory=FRONTEND_DIR, html=True), name="frontend")
    return app


def log_link(text):
    """Connection messages in the terminal, with the time (only printed when they change)."""
    print("[%s] Link: %s" % (time.strftime("%H:%M:%S"), text), flush=True)


def main():
    p = argparse.ArgumentParser(description="Pair C backend (dashboard server).")
    p.add_argument("--port", help="real Pico COM port, e.g. COM5, or 'auto' to find it by USB id. Leave out to use the SIMULATOR.")
    p.add_argument("--baud", type=int, default=115200)
    p.add_argument("--sim-speed", type=float, default=1.0, help="simulator speed (1 = real time)")
    p.add_argument("--sim-garbage", type=int, default=0,
                   help="simulator sends a broken line every N lines (robustness test)")
    p.add_argument("--host", default="127.0.0.1")
    p.add_argument("--http-port", type=int, default=8000)
    p.add_argument("--camera", type=int, default=0, help="camera index for the picture check (default 0)")
    p.add_argument("--warmup", type=int, default=30, help="camera frames to skip before the check (default 30)")
    p.add_argument("--no-live", action="store_true",
                   help="do not watch the puzzle all the time: open the camera only for each check (as before)")
    p.add_argument("--no-vision", action="store_true",
                   help="do not use the camera: every validation answers error")
    p.add_argument("--pico-listen", metavar="HOST:PORT",
                   help="also accept the Pico W over Wi-Fi (TCP), e.g. 0.0.0.0:5005 (allow the port in the firewall)")
    p.add_argument("--wifi-listen", metavar="HOST:PORT",
                   help="REAL Pico dashboard and controls over Wi-Fi TCP; do not combine with --port")
    args = p.parse_args()
    if args.wifi_listen and (args.port or args.pico_listen):
        raise SystemExit("--wifi-listen owns the Pico TCP session; use it without --port or --pico-listen")
    listen = None
    if args.pico_listen:
        try:
            listen = parse_listen(args.pico_listen)
        except ValueError as e:
            raise SystemExit("--pico-listen: %s" % e)

    watch = None
    if args.no_vision:
        validator = no_vision_validator
        print("Vision OFF (--no-vision): every validation answers error.")
    else:
        if args.no_live:
            validator = CameraValidator(camera_index=args.camera, warmup=args.warmup)
        else:
            from backend.camera_watch import CameraWatch
            watch = CameraWatch(args.camera, args.warmup, log=log_link)
            validator = CameraValidator(camera_index=args.camera, warmup=args.warmup, check=watch.check)
            print("Live camera: the server keeps the camera open (no other program can use it). --no-live = off.")
        print("Vision ON: camera %d, warm-up %d frames. Frames + results are saved in logs\\."
              % (args.camera, args.warmup))
        size = CameraValidator.profile_size()
        print("Camera size: %s" % ("asks %dx%d (region profile '%s')" % (size + (CAMERA_PROFILE,)) if size else
              "no '%s' region profile yet -> camera default size, checks answer error" % CAMERA_PROFILE))

    code = load_access_code()
    if code is None:
        print("WARNING: access code NOT configured -> nobody can log in.")
        print('  Set it in this PowerShell window:  $env:%s = "your-team-code"' % ACCESS_CODE_ENV)
        print("  or put it on the first line of %s, then start again." % ACCESS_CODE_FILE.name)
    else:
        print("Access code is configured (not printed).")

    if args.wifi_listen:
        try:
            wifi_host, wifi_port = parse_listen(args.wifi_listen)
            wifi_server = WifiInboundServer(wifi_host, wifi_port)
        except (ValueError, OSError) as e:
            raise SystemExit("--wifi-listen: %s" % e)
        print("Using REAL Pico over Wi-Fi TCP on %s:%d. Waiting for Pico outbound connection." %
              (wifi_host, wifi_server.port))
        app = create_app(wifi_server.accept, source="pico", validator=validator,
                         access_code=code, link_name="Wi-Fi TCP %s:%d" % (wifi_host, wifi_server.port),
                         log=log_link, transport_kind="wifi", wifi_server=wifi_server, camera_watch=watch)
    elif args.port:
        print("Using REAL Pico on %s. Close the VS Code Serial Monitor first." % args.port)
        def open_live_transport():
            port = args.port
            if port.lower() == "auto":
                from backend.ports import find_pico_port
                port, why = find_pico_port()
                if port is None:
                    raise ConnectionError(why)
            return SerialTransport(port, args.baud)
        app = create_app(open_live_transport, source="pico",
                         validator=validator, access_code=code, link_name=args.port, log=log_link,
                         pico_listen=listen, camera_watch=watch)
    else:
        print("Using the SIMULATOR (no Pico). Every value is labelled source=sim.")
        app = create_app(lambda: SimPico(speed=args.sim_speed, garbage_every=args.sim_garbage, interactive=True),
                         source="sim", validator=validator, access_code=code,
                         link_name="simulator", log=log_link, pico_listen=listen, camera_watch=watch)

    import uvicorn
    print("Open http://%s:%d/ in your browser. Stop with Ctrl+C." % (args.host, args.http_port))
    uvicorn.run(app, host=args.host, port=args.http_port, log_level="warning")


if __name__ == "__main__":
    main()
