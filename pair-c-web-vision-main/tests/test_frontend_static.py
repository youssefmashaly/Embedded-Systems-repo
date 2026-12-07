"""Static checks on the frontend files (no browser needed)."""
import re
from pathlib import Path

FE = Path(__file__).resolve().parents[1] / "frontend"
HTML = (FE / "index.html").read_text(encoding="utf-8")
JS = (FE / "app.js").read_text(encoding="utf-8")


def test_every_id_used_in_js_exists_in_html():
    used = set(re.findall(r'\$\("([\w-]+)"\)', JS))
    have = set(re.findall(r'\bid="([\w-]+)"', HTML))
    assert used, "no ids found"
    assert not (used - have), f"missing in index.html: {sorted(used - have)}"


def test_page_never_sends_on_websocket():
    assert "ws.send" not in JS and ".send(" not in JS


def test_no_external_urls_in_frontend():
    for f in FE.rglob("*"):
        if f.suffix in {".html", ".js", ".css"}:
            text = f.read_text(encoding="utf-8")
            urls = [u for u in re.findall(r"https?://[^\s\"')]+", text)
                    if "www.w3.org/2000/svg" not in u]
            assert not urls, f"{f.name}: {urls}"
