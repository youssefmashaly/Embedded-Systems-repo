# Archive: the OLD puzzle cards (until 2026-12-13)

The 9 cards were physically replaced on 2026-12-13 (the old ones got stuck). Same GTA VI cover, same machine,
same channels and cell numbers, but the new cards have a different shape and look. Everything below was built
from the OLD cards and is kept only for history. The code no longer reads any of it.

| Here | Was | What it is |
|---|---|---|
| `reference/machine_correct_01.jpg` | `vision/reference/` | phone photo (1512x2016) of the old cards, the old tile source |
| `tiles/` | `vision/reference/tiles/` | the 9 old reference tiles + `tiles.json` + contact sheet |
| `test_images/synthetic_manifest.json` | `vision/test_images/` | list of the old SYNTHETIC pictures and their expected results |
| `test_images/synthetic_*.jpg` | `vision/test_images/` | the old SYNTHETIC pictures (not in git, ~12 MB) |
| `docs/TOLERANCES.md` | `docs/` | the old SYNTHETIC tolerance report (thresholds hist 0.66 / layout 0.50 / margin 0) |

The old region profile `reference_photo` is kept in `vision/vision_config.json` under `archive_old_cards`.
Nothing here was ever VERIFIED on real photos.
