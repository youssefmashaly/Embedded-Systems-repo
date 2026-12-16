r"""
rectify.py - moving camera: find the 4 ArUco markers, straighten the picture back to the REFERENCE geometry.

The laptop camera is put in front of the machine each time (higher, lower, closer, farther). 4 printed markers
(vision\make_markers.py) sit on the front of the two outer channels:  TL = ID 0, TR = ID 1 (high),
BL = ID 3, BR = ID 2 (low). Their corners were stored once from the reference picture (--store-reference).
For every camera picture: find the 4 markers -> homography from their 16 corners to the stored corners ->
warp the picture to the reference size (1920x1080) -> the EXISTING pipeline runs on it (profile "camera",
tiles, thresholds) exactly as on the reference.

Gates (vision_config.json -> rectify -> gates; starting values, NOT VERIFIED). Each failure is an error with a reason:
    hard:  at least 3 of the 4 markers found (exactly 3 = DEGRADED: the fit uses those 3 and the answer says which
           one was missing, e.g. TR / BR hidden by the carriage near HOME; 2 or fewer = error naming them) |
           markers big enough in the raw picture (>= 60 px: camera too far) | small residual after the fit (markers
           on one plane) | panel fully in view | warp does not enlarge too much (resolution) | sharp enough (blur)
    wide:  camera angle (pitch / yaw / roll) and distance, estimated from the homography with an ASSUMED 70 degree
           horizontal field of view (NOT VERIFIED: the real laptop camera was not measured)
    3 frames: the median marker corners are used; if a corner moves more than max_frame_motion_px between the
           frames, the camera is moving -> error (the validator retries first)

Run (from pair-c-web-vision-main, venv active):
    python vision\rectify.py --store-reference <photo with the 4 markers>     # once, after a new reference photo
    python vision\rectify.py --image <picture>                                # status + straightened picture
    python vision\rectify.py --live --camera 0                                # live preview before a demo (q = quit)
"""
import argparse
import json
import sys
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))   # so "vision" imports
import vision  # noqa: E402,F401  (sets the OpenCV camera variables: must come before cv2)

import cv2  # noqa: E402
import numpy as np

from vision import segmentation as S  # noqa: E402

VISION_DIR = Path(__file__).resolve().parent
CONFIG_PATH = VISION_DIR / "vision_config.json"
DEBUG_DIR = VISION_DIR / "debug"
NAMES = {0: "TL", 1: "TR", 2: "BR", 3: "BL"}
DEFAULT_GATES = {
    "min_marker_side_px": 60.0, "max_residual_px": 3.0, "max_upscale": 1.7, "min_sharpness": 8.0,
    "max_pitch_deg": 30.0, "max_yaw_deg": 25.0, "max_roll_deg": 15.0, "distance_ratio": [0.6, 1.6],
    "max_frame_motion_px": 3.0, "panel_margin_px": 5.0,
}


class RectifyError(Exception):
    """The picture cannot be straightened (reason in the message). info = numbers measured so far."""

    def __init__(self, msg, info=None):
        super().__init__(msg)
        self.info = info or {}


# ------------------------------------------------------------------ config
def settings(cfg):
    rc = cfg.get("rectify") or {}
    gates = dict(DEFAULT_GATES, **{k: v for k, v in (rc.get("gates") or {}).items() if not k.startswith("_")})
    return rc, gates


def reference_corners(rc):
    ref = rc.get("reference") or {}
    pts = ref.get("marker_corners_px")
    if not pts:
        raise RectifyError("marker reference not stored: run python vision\\rectify.py --store-reference <photo>")
    return {int(k): np.float32(v) for k, v in pts.items()}, tuple(ref["image_size"])


# ------------------------------------------------------------------ detection
def detect(img, rc=None):
    """{marker id: 4x2 corners} for every marker of the dictionary seen (first one if a marker is seen twice)."""
    rc = rc or {}
    gray = img if img.ndim == 2 else cv2.cvtColor(img, cv2.COLOR_BGR2GRAY)
    dictionary = cv2.aruco.getPredefinedDictionary(getattr(cv2.aruco, rc.get("aruco_dict", "DICT_4X4_50")))
    params = cv2.aruco.DetectorParameters()
    params.cornerRefinementMethod = cv2.aruco.CORNER_REFINE_SUBPIX
    corners, ids, _ = cv2.aruco.ArucoDetector(dictionary, params).detectMarkers(gray)
    found = {}
    if ids is not None:
        for quad, mid in zip(corners, ids.flatten()):
            found.setdefault(int(mid), quad.reshape(4, 2).astype(np.float32))
    return found


def marker_side(quad):
    return float(np.mean([np.linalg.norm(quad[i] - quad[(i + 1) % 4]) for i in range(4)]))


def missing_names(found):
    return ["%s (ID %d)" % (NAMES[i], i) for i in range(4) if i not in found]


def missing_reason(found):
    """Error text if too few markers for a fit (2 or fewer), else None (4 = normal, 3 = degraded)."""
    miss = missing_names(found)
    if len([i for i in range(4) if i in found]) >= 3:
        return None
    return "markers not found: %s (at least 3 of the 4 are needed)" % ", ".join(miss)


# ------------------------------------------------------------------ geometry
def _jacobian(H, p, eps=0.5):
    def f(q):
        v = H @ np.array([q[0], q[1], 1.0])
        return v[:2] / v[2]
    p = np.asarray(p, float)
    dx = (f(p + [eps, 0]) - f(p - [eps, 0])) / (2 * eps)
    dy = (f(p + [0, eps]) - f(p - [0, eps])) / (2 * eps)
    return np.column_stack([dx, dy])


def camera_matrix(size, hfov_deg):
    w, h = size
    f = (w / 2.0) / np.tan(np.radians(hfov_deg) / 2.0)
    return np.array([[f, 0, w / 2.0], [0, f, h / 2.0], [0, 0, 1.0]])


def pose(H_r2f, ref_size, frame_size, hfov_deg, centre_ref):
    """Camera angles relative to the reference camera (which is assumed to look straight at the panel), and the
    distance ratio (> 1 = farther than at the reference). Uses an ASSUMED field of view: NOT VERIFIED."""
    Kr, Kf = camera_matrix(ref_size, hfov_deg), camera_matrix(frame_size, hfov_deg)
    M = np.linalg.inv(Kf) @ H_r2f @ Kr
    if M[2, 2] < 0:
        M = -M
    s = (np.linalg.norm(M[:, 0]) + np.linalg.norm(M[:, 1])) / 2.0
    r1, r2 = M[:, 0] / s, M[:, 1] / s
    U, _, Vt = np.linalg.svd(np.column_stack([r1, r2, np.cross(r1, r2)]))
    R = U @ Vt
    if np.linalg.det(R) < 0:
        R = U @ np.diag([1, 1, -1]) @ Vt
    # R = Rz(roll) . Rx(pitch) . Ry(yaw)  (yaw first, then pitch, then roll; same order as vision/synth.py)
    pitch = np.degrees(np.arcsin(np.clip(R[2, 1], -1, 1)))
    yaw = np.degrees(np.arctan2(-R[2, 0], R[2, 2]))
    roll = np.degrees(np.arctan2(-R[0, 1], R[1, 1]))
    scale = np.sqrt(abs(np.linalg.det(_jacobian(H_r2f, centre_ref))))     # frame px per reference px
    return {"pitch_deg": round(float(pitch), 1), "yaw_deg": round(float(yaw), 1), "roll_deg": round(float(roll), 1),
            "distance_ratio": round(float(1.0 / scale), 3)}


def panel_points(cfg, rc, ref_size):
    """Panel corners (+ the ROI below) and centre in REFERENCE pixels, from the clicked region of the profile."""
    region = S.get_region(cfg, rc.get("profile", "camera"), ref_size)
    c = np.float32(region["panel_corners_px"])
    ext = float(region.get("roi_extend_below_frac", 0.0))
    bl, br = c[3] + (c[3] - c[0]) * ext, c[2] + (c[2] - c[1]) * ext
    pts = np.float32([c[0], c[1], br, bl])
    return pts, pts.mean(axis=0)


def sharpness(img, box):
    x0, y0, x1, y1 = [int(round(v)) for v in box]
    g = cv2.cvtColor(img[max(0, y0):y1, max(0, x0):x1], cv2.COLOR_BGR2GRAY)
    if g.size == 0:
        return 0.0
    small = cv2.resize(g, (300, max(1, int(round(g.shape[0] * 300.0 / g.shape[1])))), interpolation=cv2.INTER_AREA)
    return float(cv2.Laplacian(small, cv2.CV_64F).var())


# ------------------------------------------------------------------ gates
def homography(found, cfg, frame_size):
    """Check the gates that need only the marker corners. Returns (H frame->reference, info) or raises."""
    rc, g = settings(cfg)
    ref, ref_size = reference_corners(rc)
    use = [i for i in range(4) if i in found]
    info = {"markers": use}
    why = missing_reason(found)
    if why:
        raise RectifyError(why, info)
    if len(use) == 3:
        info["degraded"] = "%s missing: straightened from the other 3 markers" % missing_names(found)[0]
    sides = {NAMES[i]: round(marker_side(found[i]), 1) for i in use}
    info["marker_side_px"] = sides
    if min(sides.values()) < g["min_marker_side_px"]:
        raise RectifyError("camera too far: markers too small (smallest %.0f px < %.0f px)"
                           % (min(sides.values()), g["min_marker_side_px"]), info)
    src = np.concatenate([found[i] for i in use])
    dst = np.concatenate([ref[i] for i in use])
    H, _ = cv2.findHomography(src, dst, 0)
    if H is None:
        raise RectifyError("markers do not give a usable straightening (homography failed)", info)
    proj = cv2.perspectiveTransform(src.reshape(-1, 1, 2), H).reshape(-1, 2)
    resid = float(np.sqrt(np.mean(np.sum((proj - dst) ** 2, axis=1))))
    info["residual_px"] = round(resid, 2)
    if resid > g["max_residual_px"]:
        raise RectifyError("markers do not fit one flat plane (residual %.1f px > %.1f): a marker moved, bent or was "
                           "misread" % (resid, g["max_residual_px"]), info)
    H_r2f = np.linalg.inv(H)
    panel, centre = panel_points(cfg, rc, ref_size)
    in_frame = cv2.perspectiveTransform(panel.reshape(-1, 1, 2), H_r2f).reshape(-1, 2)
    w, h = frame_size
    m = g["panel_margin_px"]
    if (in_frame[:, 0] < m).any() or (in_frame[:, 0] > w - m).any() or (in_frame[:, 1] < m).any() \
            or (in_frame[:, 1] > h - m).any():
        raise RectifyError("panel not fully in view: move the camera so the 4 markers and the 3 channels are inside "
                           "the picture", info)
    ps = pose(H_r2f, ref_size, frame_size, rc.get("hfov_deg", 70.0), centre)
    info["pose"] = ps
    for key, lim in (("pitch_deg", "max_pitch_deg"), ("yaw_deg", "max_yaw_deg"), ("roll_deg", "max_roll_deg")):
        if abs(ps[key]) > g[lim]:
            raise RectifyError("camera too oblique (%s %+.0f deg, limit %.0f; assumed field of view, NOT VERIFIED)"
                               % (key.split("_")[0], ps[key], g[lim]), info)
    lo, hi = g["distance_ratio"]
    if ps["distance_ratio"] > hi:
        raise RectifyError("camera too far (x%.2f of the reference distance > x%.2f)" % (ps["distance_ratio"], hi), info)
    if ps["distance_ratio"] < lo:
        raise RectifyError("camera too close (x%.2f of the reference distance < x%.2f)" % (ps["distance_ratio"], lo),
                           info)
    # resolution: how much the warp ENLARGES the picture over the panel (1.0 = like the reference)
    up = 0.0
    for p in list(panel) + [centre]:
        sv = np.linalg.svd(_jacobian(H_r2f, p), compute_uv=False)
        up = max(up, 1.0 / max(sv.min(), 1e-6))
    info["upscale"] = round(up, 3)
    if up > g["max_upscale"]:
        raise RectifyError("camera too far: picture too small (straightening enlarges it x%.2f > x%.2f)"
                           % (up, g["max_upscale"]), info)
    return H, info


def warp(img, H, cfg):
    rc, _ = settings(cfg)
    _, ref_size = reference_corners(rc)
    return cv2.warpPerspective(img, H, tuple(ref_size), flags=cv2.INTER_LINEAR, borderValue=(0, 0, 0))


def blur_check(warped, cfg):
    rc, g = settings(cfg)
    _, ref_size = reference_corners(rc)
    panel, _ = panel_points(cfg, rc, ref_size)
    sh = sharpness(warped, (panel[:, 0].min(), panel[:, 1].min(), panel[:, 0].max(), panel[:, 1].max()))
    if sh < g["min_sharpness"]:
        return sh, "picture too blurry after straightening (sharpness %.1f < %.1f)" % (sh, g["min_sharpness"])
    return sh, None


def check_one(img, cfg):
    """One picture: (warped picture, info) or RectifyError. Used by --image and --live."""
    rc, _ = settings(cfg)
    found = detect(img, rc)
    H, info = homography(found, cfg, (img.shape[1], img.shape[0]))
    out = warp(img, H, cfg)
    sh, why = blur_check(out, cfg)
    info["sharpness"] = round(sh, 1)
    if why:
        raise RectifyError(why, info)
    return out, info


def rectify_frames(frames, cfg, profile=None, need=1):
    """Several pictures of ONE attempt -> (straightened pictures, info). The raw pictures must have the exact size
    of a clicked region (Ahmed's rule, unless a profile is named); the MEDIAN marker corners give one homography;
    corners moving more than max_frame_motion_px between pictures = camera moving -> RectifyError."""
    rc, g = settings(cfg)
    problems, good = [], []
    for f in frames:
        if f is None or getattr(f, "ndim", 0) != 3:
            problems.append("no usable camera picture")
            continue
        try:
            S.pick_profile(cfg, (f.shape[1], f.shape[0]), profile)      # exact-size rule on the RAW frame
        except S.SegmentationError as e:
            problems.append(str(e))
            continue
        found = detect(f, rc)
        why = missing_reason(found)
        if why:
            problems.append(why)
            continue
        good.append((f, found))
    info = {"frames": len(frames), "frames_with_markers": len(good), "problems": problems}
    if len(good) < need:
        raise RectifyError(Counter(problems).most_common(1)[0][0] if problems else "no usable picture", info)
    sizes = {(f.shape[1], f.shape[0]) for f, _ in good}
    if len(sizes) > 1:
        raise RectifyError("pictures of different sizes in one attempt", info)
    common = [i for i in range(4) if all(i in fd for _, fd in good)]      # markers seen in EVERY picture
    if len(common) < 3:
        raise RectifyError("markers not found: %s (not seen in every picture; at least 3 of the 4 are needed)"
                           % ", ".join(missing_names({i: None for i in common})), info)
    med = {i: np.median(np.stack([fd[i] for _, fd in good]), axis=0).astype(np.float32) for i in common}
    motion = max(float(np.max(np.linalg.norm(fd[i] - med[i], axis=1))) for _, fd in good for i in common)
    info["corner_motion_px"] = round(motion, 2)
    if motion > g["max_frame_motion_px"]:
        raise RectifyError("camera moving: marker corners moved %.1f px between pictures (> %.1f)"
                           % (motion, g["max_frame_motion_px"]), info)
    H, hinfo = homography(med, cfg, sizes.pop())
    info.update(hinfo)
    out, sharp = [], []
    for f, _ in good:
        w = warp(f, H, cfg)
        sh, why = blur_check(w, cfg)
        sharp.append(round(sh, 1))
        if why:
            problems.append(why)
        else:
            out.append(w)
    info["sharpness"] = sharp
    if len(out) < need:
        raise RectifyError(Counter(problems).most_common(1)[0][0], info)
    return out, info


# ------------------------------------------------------------------ reference
def marker_size_check(found, cfg):
    """Sanity check with Ahmed's measurements (docs/MACHINE_MEASUREMENTS.md): on the reference photo a 30 mm marker
    must be about marker_cm x reference_px_per_cm pixels (+-20%). Returns an error text or None."""
    m = cfg.get("machine") or {}
    ppc, cm = m.get("reference_px_per_cm"), m.get("marker_cm")
    if not ppc or not cm:
        return None
    want = ppc * cm
    sides = [marker_side(q) for q in found.values()]
    bad = [s for s in sides if abs(s / want - 1.0) > 0.20]
    if bad:
        return ("markers measure %s px on the reference photo, expected about %.0f px (%.1f cm x %.1f px/cm, +-20%%): "
                "printed at the wrong size (print at 100%%) or wrong photo?" % (
                    ", ".join("%.0f" % s for s in sides), want, cm, ppc))
    return None


def store_reference(image_path, config_path=CONFIG_PATH, synthetic=False):
    img = cv2.imread(str(image_path))
    if img is None:
        raise SystemExit("cannot open %s" % image_path)
    cfg = json.loads(Path(config_path).read_text(encoding="utf-8"))
    rc = cfg.setdefault("rectify", {})
    found = detect(img, rc)
    miss = missing_names(found)
    if miss:
        raise SystemExit("ERROR: the reference photo must show all 4 markers; not found: %s" % ", ".join(miss))
    sanity = marker_size_check(found, cfg)
    if sanity:
        raise SystemExit("ERROR: %s" % sanity)
    try:
        rel = str(Path(image_path).resolve().relative_to(VISION_DIR)).replace("\\", "/")
    except ValueError:
        rel = str(image_path)
    rc["reference"] = {
        "image": rel, "image_size": [img.shape[1], img.shape[0]], "synthetic": bool(synthetic),
        "marker_corners_px": {str(i): np.round(found[i], 2).tolist() for i in range(4)},
        "_note": ("SYNTHETIC markers drawn on the reference photo (no real markers exist yet): replace by a real "
                  "photo with the printed markers (docs/VISION_SUCCESS_CRITERIA.md, rebuild plan)" if synthetic
                  else "real reference photo with the printed markers"),
    }
    Path(config_path).write_text(json.dumps(cfg, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    return rc["reference"]


# ------------------------------------------------------------------ CLI
def status_text(img, cfg):
    try:
        out, info = check_one(img, cfg)
        p = info.get("pose", {})
        head = "OK (DEGRADED: %s)" % info["degraded"] if info.get("degraded") else "OK"
        return True, (head + "  pitch %+.0f yaw %+.0f roll %+.0f  distance x%.2f  smallest marker %.0f px  residual %.1f px"
                      % (p.get("pitch_deg", 0), p.get("yaw_deg", 0), p.get("roll_deg", 0), p.get("distance_ratio", 0),
                         min(info["marker_side_px"].values()), info["residual_px"])), out, info
    except RectifyError as e:
        return False, "NOT OK: %s" % e, None, e.info


def draw_markers(img, found):
    vis = img.copy()
    for i, q in found.items():
        cv2.polylines(vis, [np.int32(q)], True, (0, 255, 0), 3)
        cv2.putText(vis, "%s %d" % (NAMES.get(i, "?"), i), tuple(np.int32(q[0]) + [0, -8]),
                    cv2.FONT_HERSHEY_SIMPLEX, 1.0, (0, 255, 0), 2)
    return vis


def live(camera_index, cfg, width, height):
    from vision.camera import CameraError, open_camera
    try:
        cap = open_camera(camera_index, width, height)
    except CameraError as e:
        print("camera: %s" % e)
        return 2
    print("Live marker check. Press q to quit.")
    try:
        while True:
            ok, frame = cap.read()
            if not ok or frame is None:
                print("camera: no picture")
                return 2
            good, text, _, _ = status_text(frame, cfg)
            vis = draw_markers(frame, detect(frame, settings(cfg)[0]))
            cv2.rectangle(vis, (0, 0), (vis.shape[1], 50), (0, 0, 0), -1)
            cv2.putText(vis, text[:110], (10, 35), cv2.FONT_HERSHEY_SIMPLEX, 0.9, (0, 255, 0) if good else (0, 0, 255), 2)
            cv2.imshow("rectify --live (q = quit)", cv2.resize(vis, None, fx=0.5, fy=0.5) if vis.shape[1] > 1280 else vis)
            if cv2.waitKey(1) & 0xFF == ord("q"):
                return 0
    finally:
        cap.release()
        cv2.destroyAllWindows()


def main(argv=None):
    ap = argparse.ArgumentParser(description="Moving camera: markers -> straightened picture.")
    ap.add_argument("--store-reference", metavar="PHOTO", help="store the 4 marker positions of this reference photo")
    ap.add_argument("--synthetic", action="store_true", help="with --store-reference: the markers were DRAWN")
    ap.add_argument("--image", help="check one picture, save the straightened picture to vision\\debug")
    ap.add_argument("--live", action="store_true", help="live preview with markers and the status line")
    ap.add_argument("--camera", type=int, default=0)
    ap.add_argument("--width", type=int, default=1920)
    ap.add_argument("--height", type=int, default=1080)
    args = ap.parse_args(argv)
    if args.store_reference:
        ref = store_reference(args.store_reference, synthetic=args.synthetic)
        print("Stored the 4 marker positions of %s (%dx%d)%s" % (ref["image"], ref["image_size"][0],
              ref["image_size"][1], " - SYNTHETIC" if ref["synthetic"] else ""))
        return 0
    cfg = S.load_config()
    if args.image:
        img = cv2.imread(args.image)
        if img is None:
            print("cannot open %s" % args.image)
            return 2
        good, text, out, info = status_text(img, cfg)
        print(text)
        if good:
            DEBUG_DIR.mkdir(exist_ok=True)
            path = DEBUG_DIR / ("rectified_%s.jpg" % Path(args.image).stem)
            cv2.imwrite(str(path), out)
            print("straightened picture: %s" % path)
        return 0 if good else 1
    if args.live:
        return live(args.camera, cfg, args.width, args.height)
    ap.error("give --store-reference, --image or --live")


if __name__ == "__main__":
    sys.exit(main())
