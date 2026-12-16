"""
camera_watch.py - the ONE owner of the laptop camera while the server runs: it looks at the puzzle all the time.

Two threads:
    grab      keeps the camera open and reads every frame, so the newest picture is always really new (nothing old
              waits in the camera buffer). Reopens the camera by itself when it is lost, frozen or black
    analyse   measures the newest picture (vision/puzzle_validator.py, normal + mirrored), a few per second, and
              keeps a short window of results

What comes out:
    snapshot()         the live state for the dashboard: camera, puzzle state, 9 cells, mirrored, glare
        CORRECT        all 9 cells matched in each of the last AGREE pictures
        NOT_CORRECT    wrong / missing cards in each of the last AGREE pictures
        UNCERTAIN      hidden by glare, no card recognised, or the pictures do not agree
        CAMERA_ERROR   no camera, black picture, frozen picture, or no new picture for STALE_S
    check(...)         the answer to one validation_requested, for CameraValidator. Only pictures whose reading STARTED
                       after the request (+ BUFFER_S) count, never the live state. Same rules, thresholds and retries
                       as validate_from_camera(); same guard: "verified" is not true -> error
    game_check()       the end-of-round check for the PLAY page (Team 71): the same fresh pictures and rules as
                       check(), with "verified" REPORTED in the answer instead of enforced. Never sent to the Pico
    latest_jpeg()      the newest picture as a small JPEG, for the laptop view of the PLAY page
Independent of the Pico: nothing here sends anything to the machine.
"""
import threading
import time
import zlib

import numpy as np

AGREE = 3                   # pictures in a row that must say the same
MAX_FPS = 4.0               # pictures measured per second, at most (leaves the processor time for the rest)
STALE_S = 2.0               # no new picture for this long -> CAMERA_ERROR
REOPEN_S = 2.0              # pause between two tries to open the camera
REOPEN_AFTER_S = 5.0        # frozen / black / silent for this long -> close and open the camera again
BUFFER_S = 0.15             # a picture read this soon after a request may still come from the camera's buffer
BLACK_BELOW = 8.0           # mean grey level of "no picture at all"
GLARE_SHARE = 0.25          # a cell with more than this share burnt out -> reflection warning


class CameraWatch:
    def __init__(self, camera_index=0, warmup=30, open_camera=None, clock=time.monotonic, log=None, config=None):
        """open_camera(index, width, height) -> object with read() -> (ok, frame) and release(); default = the real
        camera. config(): the vision config (default: vision_config.json, read again when the file changes)."""
        self.camera_index, self.warmup = camera_index, warmup
        self._open = open_camera
        self.clock, self._log = clock, log
        self._config = config
        self._cfg_cache = (None, None)
        self.on_change = None                        # called from a thread after every measured picture
        self._cond = threading.Condition()
        self._stop = threading.Event()
        self._threads = []
        self._latest = None                          # (number, reading started at, frame): newest NEW picture
        self._new_at = None                          # when the last new (not repeated) picture arrived
        self._camera, self._camera_text = "OPENING", "opening the camera"
        self._window = []                            # last measured pictures: dict(no, t, analysis, single)
        self._no_measured = 0
        self._ms, self._times = None, []
        self._ready_error = None

    # ------------------------------------------------------------ life
    def start(self):
        if not self._threads:
            self._stop.clear()
            self._threads = [threading.Thread(target=f, daemon=True, name="camera-" + n)
                             for f, n in ((self._grab_loop, "grab"), (self._analyse_loop, "analyse"))]
            for t in self._threads:
                t.start()

    def stop(self):
        self._stop.set()
        with self._cond:
            self._cond.notify_all()
        for t in self._threads:
            t.join(timeout=3)
        self._threads = []

    def config(self):
        if self._config is not None:
            return self._config()
        from vision import segmentation as S
        stamp = S.CONFIG_PATH.stat().st_mtime
        if self._cfg_cache[0] != stamp:
            self._cfg_cache = (stamp, S.load_config())
        return self._cfg_cache[1]

    def _set_camera(self, status, text):
        with self._cond:
            changed = (status, text) != (self._camera, self._camera_text)
            self._camera, self._camera_text = status, text
            if status != "LIVE":
                self._window = []                    # nothing seen before a camera problem may count afterwards
        if changed and self._log:
            self._log("Camera: %s (%s)" % (status, text))
        if changed and self.on_change:
            self.on_change()

    # ------------------------------------------------------------ thread 1: the camera
    def _grab_loop(self):
        while not self._stop.is_set():
            cap = None
            try:
                self._set_camera("OPENING", "opening camera %d" % self.camera_index)
                cap = self._open_now()
                self._read_until_bad(cap)
            except Exception as e:
                self._set_camera("LOST", str(e) or e.__class__.__name__)
            finally:
                if cap is not None:
                    try:
                        cap.release()
                    except Exception:
                        pass
            self._stop.wait(REOPEN_S)

    def _open_now(self):
        opener = self._open
        if opener is None:
            from vision.camera import open_camera as opener
        try:
            size = next(r["image_size"] for k, r in (self.config().get("regions") or {}).items() if not k.startswith("_"))
        except Exception:
            size = (None, None)                      # no region clicked yet: the check answers error anyway
        return opener(self.camera_index, size[0], size[1])

    def _read_until_bad(self, cap):
        """Read frames until the camera has to be opened again (returns or raises)."""
        mark, number = None, 0
        good_at = self.clock()                       # last time everything was fine
        skip = max(0, int(self.warmup))
        while not self._stop.is_set():
            started = self.clock()
            ok, frame = cap.read()
            now = self.clock()
            if not ok or frame is None:
                if now - good_at > STALE_S:
                    raise RuntimeError("the camera gives no picture (unplugged, or used by another program?)")
                time.sleep(0.03)
                continue
            if skip > 0:                             # brightness / focus settle first
                skip -= 1
                good_at = now
                continue
            small = np.ascontiguousarray(frame[::8, ::8])
            crc = zlib.crc32(small)
            if float(small.mean()) < BLACK_BELOW:
                self._set_camera("BLACK", "the camera picture is black (covered, or the Windows camera setting)")
            elif crc == mark:                        # exactly the same picture again: a real camera always has noise
                if now - good_at > STALE_S:
                    self._set_camera("FROZEN", "the camera repeats the same picture")
            else:
                good_at = now
                number += 1
                if self._camera != "LIVE":
                    self._set_camera("LIVE", "%dx%d" % (frame.shape[1], frame.shape[0]))
                with self._cond:
                    self._latest = ((self._latest[0] if self._latest else 0) + 1, started, frame)
                    self._new_at = now
                    self._cond.notify_all()
            mark = crc
            if now - good_at > REOPEN_AFTER_S:
                return

    # ------------------------------------------------------------ thread 2: the measuring
    def _analyse_loop(self):
        last, next_at = 0, 0.0
        while not self._stop.is_set():
            with self._cond:
                self._cond.wait_for(lambda: self._stop.is_set() or (self._latest and self._latest[0] > last), timeout=0.5)
                item = self._latest
            if self._stop.is_set():
                return
            if item is None or item[0] <= last:
                continue
            pause = next_at - self.clock()
            if pause > 0:
                self._stop.wait(pause)
                with self._cond:
                    item = self._latest              # the newest one after the pause
            last, started, frame = item
            begin = self.clock()
            next_at = begin + 1.0 / MAX_FPS
            try:
                from vision import puzzle_validator as PV
                cfg = self.config()
                th, label = PV.thresholds(cfg)
                analysis = PV.analyse_frame(frame, cfg, PV.reference(cfg), th)
                single, _ = PV.decide_analyses([analysis], th, label)
                problem = None
            except Exception as e:                   # tiles / thresholds / region missing: say it, never guess
                analysis, single, problem = None, None, "validator not ready: %s" % e
            done = self.clock()
            with self._cond:
                self._ready_error = problem
                if analysis is not None and self._camera == "LIVE":
                    self._no_measured += 1
                    self._window = (self._window + [dict(no=self._no_measured, t=started, analysis=analysis,
                                                         single=single, frame=frame)])[-5:]
                    self._ms = 1000.0 * (done - begin)
                    self._times = [t for t in self._times if done - t < 10.0] + [done]
                self._cond.notify_all()
            if self.on_change:
                self.on_change()

    # ------------------------------------------------------------ the answer for one request
    def check(self, *_args, require_verified=True, **_kwargs):
        """(result dict, last picture) for CameraValidator: one fresh check, as validate_from_camera() does it.
        require_verified=False only for game_check(): the Pico answer always keeps the guard."""
        from vision import puzzle_validator as PV
        asked = self.clock()
        try:
            cfg = self.config()
            th, label = PV.thresholds(cfg)
        except Exception as e:
            return {"result": "error", "reason": "validator not ready: %s" % e, "wrong_cells": []}, None
        if require_verified and th.get("verified") is not True:
            return PV.not_verified(), None
        want = int(min(5, max(3, th.get("frames", 3))))
        end = asked + float(th.get("time_budget_s", 8.0))
        seen, batch, out, attempts, frame = 0, [], None, 0, None
        while attempts <= int(th.get("max_retries", 3)):
            with self._cond:
                if self._camera != "LIVE":
                    batch = []                       # never mix pictures from before and after a camera problem
                fresh = [w for w in self._window if w["t"] >= asked + BUFFER_S and w["no"] > seen]
                if not fresh:
                    left = end - self.clock()
                    if left <= 0 or self._stop.is_set():
                        break
                    self._cond.wait(min(left, 0.25))
                    continue
            item = fresh[0]
            seen = item["no"]
            batch.append(item)
            if len(batch) < want:
                continue
            attempts += 1
            frame = batch[-1]["frame"]
            if (cfg.get("rectify") or {}).get("enabled"):            # marker idea (switched off): needs the raw pictures
                out, retry = PV.decide_attempt([b["frame"] for b in batch], cfg, PV.reference(cfg), th, label)
            else:
                out, retry = PV.decide_analyses([b["analysis"] for b in batch], th, label)
                out = PV._plain(out)
            if not retry:
                return dict(out, attempts=attempts), frame
            batch = []
        status, text = self._camera_now()
        if status != "LIVE":
            reason = "camera: " + text
        elif out is None:
            reason = self._ready_error or "camera: only %d new pictures in time" % len(batch)
        else:
            reason = out["reason"]
        return dict(out or {}, result="error", wrong_cells=[], attempts=attempts,
                    reason="%s (after %d attempt%s)" % (reason, attempts, "" if attempts == 1 else "s")), frame

    def game_check(self):
        """(result dict + "verified", last picture): the PLAY page's end-of-round check. Only pictures taken after
        this call, the same thresholds and retries; unreadable -> error. The answer says whether the thresholds
        were confirmed on real photos ("verified"); it is shown to the players, never sent to the Pico."""
        try:
            from vision import puzzle_validator as PV
            verified = PV.thresholds(self.config())[0].get("verified") is True
        except Exception:
            verified = False
        out, frame = self.check(require_verified=False)
        return dict(out, verified=verified), frame

    def latest_jpeg(self, max_width=800, quality=80):
        """The newest camera picture as JPEG bytes (smaller copy), or None when the camera is not live."""
        status, _ = self._camera_now()
        with self._cond:
            item = self._latest
        if status != "LIVE" or item is None:
            return None
        import cv2
        frame = item[2]
        h, w = frame.shape[:2]
        if w > max_width:
            frame = cv2.resize(frame, (max_width, max(1, int(h * max_width / w))), interpolation=cv2.INTER_AREA)
        ok, buf = cv2.imencode(".jpg", frame, [cv2.IMWRITE_JPEG_QUALITY, int(quality)])
        return buf.tobytes() if ok else None

    # ------------------------------------------------------------ the live state
    def _camera_now(self):
        """Camera status right now. Also true when the camera driver hangs inside read()."""
        status, text = self._camera, self._camera_text
        if status == "LIVE" and (self._new_at is None or self.clock() - self._new_at > STALE_S):
            return "LOST", "no new picture for more than %.0f s" % STALE_S
        return status, text

    def snapshot(self):
        with self._cond:
            status, text = self._camera_now()
            window = [w for w in self._window if self.clock() - w["t"] <= STALE_S + AGREE]
            verified = False
            try:
                from vision import puzzle_validator as PV
                verified = PV.thresholds(self.config())[0].get("verified") is True
            except Exception:
                pass
            out = {"enabled": True, "camera": status, "camera_text": text, "verified": verified, "state": "UNCERTAIN",
                   "reason": "", "mirrored": None, "cells": [], "wrong_cells": [], "glare": False, "fps": 0.0,
                   "ms_per_picture": None if self._ms is None else round(self._ms), "age_s": None}
            if status != "LIVE":
                return dict(out, state="CAMERA_ERROR", reason=text)
            if not window:
                slow = self._ms is not None and self._ms > 1000
                return dict(out, reason=self._ready_error or (
                    "one picture takes %.1f s to check: the computer is too busy" % (self._ms / 1000) if slow
                    else "waiting for the first pictures"))
            age = self.clock() - window[-1]["t"]
            out["age_s"] = round(age, 1)
            if age > STALE_S:
                return dict(out, state="CAMERA_ERROR", reason="the last checked picture is %.0f s old" % age)
            if len(self._times) > 1:
                out["fps"] = round((len(self._times) - 1) / max(1e-6, self._times[-1] - self._times[0]), 1)
            last = [w["single"] for w in window[-AGREE:]]
            now = last[-1]
            out.update(reason=now["reason"], mirrored=now["mirrored"],
                       cells=[{"cell": c["cell"], "status": c["status"], "match": c["own"], "visible": c["visible"],
                               "reason": c["reason"]} for c in now["cells"]])
            out["glare"] = any(c["visible"] < 1 - GLARE_SHARE for c in out["cells"])
            says = {a["result"] for a in last}
            sides = {a["mirrored"] for a in last}
            if len(last) == AGREE and says == {"valid"} and len(sides) == 1:
                out["state"] = "CORRECT"
            elif len(last) == AGREE and says == {"invalid"}:
                out["state"] = "NOT_CORRECT"
                out["wrong_cells"] = sorted(set.intersection(*[set(a["wrong_cells"]) for a in last]) or set(now["wrong_cells"]))
            elif len(last) < AGREE:
                out["reason"] = "looking (%d of %d pictures)" % (len(last), AGREE)
            elif len(says) > 1:
                out["reason"] = "the pictures do not agree yet: " + now["reason"]
            return out
