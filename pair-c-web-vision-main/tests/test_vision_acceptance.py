"""Acceptance test of the camera check (docs/VISION_SUCCESS_CRITERIA.md, "How it is checked").

Loads vision/test_images/synthetic_manifest.json, re-makes the SYNTHETIC pictures if any is missing
(vision/make_synthetic.py, same seeds), runs every picture through the validator with profile "camera" and fails
on ANY picture whose answer breaks the contract. The table (image, expected, got, wrong cells) is printed.
The group "camera" (moving camera) is checked with the marker straightening ON (vision/rectify.py); its markers are
SYNTHETIC (drawn on the reference photo) and the camera moves use an ASSUMED 70 degree field of view.

SYNTHETIC only: the tiles come from the same reference photo, so a PASS here tests the logic, it is NOT evidence
that the real machine works. Thresholds = provisional_synthetic (NOT VERIFIED on real photos).
Run:  python -m pytest tests\\test_vision_acceptance.py -s
"""
import json

import pytest

from vision import make_synthetic as MS
from vision import segmentation as S

needs_inputs = pytest.mark.skipif(
    not MS.SOURCE.exists() or not (MS.TILES_DIR / "tiles.json").exists()
    or MS.PROFILE not in (MS.Y.old_config().get("regions") or {}),
    reason="reference photo, tiles or the clicked 'camera' region not present")


@needs_inputs
def test_every_synthetic_picture_meets_the_contract():
    if MS.MANIFEST.exists():
        manifest = json.loads(MS.MANIFEST.read_text(encoding="utf-8"))
        if MS.images_missing(manifest):
            manifest = MS.make_all()
    else:
        manifest = MS.make_all()
    assert not MS.images_missing(manifest)
    rows = MS.evaluate(manifest)
    print("\n" + MS.table(rows))
    failed = [r for r in rows if not r["pass"]]
    assert not failed, "%d picture(s) break the contract:\n%s" % (len(failed), MS.table(failed))
    # never a false valid: no wrong / error / out-of-margin picture may answer valid
    assert not [r for r in rows if r["got"] == "valid" and r["expected"] in ("invalid", "error", "not_valid")]
