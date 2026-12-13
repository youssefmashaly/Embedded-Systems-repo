"""Static checks on the frontend files (no browser needed)."""
import re
import shutil
import subprocess
from pathlib import Path
import pytest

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


def test_six_real_controls_use_the_authorized_http_route():
    assert "<div id=\"flags\"" in HTML
    for action in ("column_1", "column_2", "column_3", "drop", "confirm", "start_over"):
        assert action in JS
    assert 'document.createElement("button")' in JS
    assert 'fetch("/api/control"' in JS
    assert "snap.control_ready" in JS
    assert "pill.disabled" in JS


def test_homing_hardware_panel_is_separate_from_game_controls():
    for name in ("hardware-test-h", "test-buzzer", "test-drop", "test-reset-status",
                 "ht-sonar-raw", "ht-sonar-filtered", "safe-pwm", "safe-reason"):
        assert f'id="{name}"' in HTML
    assert 'fetch("/api/hardware-test"' in JS
    assert 'fetch("/api/control"' in JS
    assert "HOMING:" in JS and "sonar_filtered_cm" in JS


def test_manual_demo_reuses_all_column_drop_buttons_and_labels_separate_counts():
    assert 'id="manual-demo-toggle"' in HTML
    assert 'id="manual-demo-confirm"' in HTML
    assert '"demo_select_1"' in JS and '"demo_select_2"' in JS and '"demo_select_3"' in JS and '"demo_drop"' in JS
    assert 'MANUAL SONAR DEMO' in JS and 'BENCH drops' in JS
    assert 'manual_demo' in JS and 'demo.aligned' in JS
    assert 'id="manual-demo-position"' in HTML and 'id="manual-demo-drop-phase"' in HTML
    assert 'WAITING FOR POSITION' in JS and 'SENSOR UNSTABLE' in JS and 'manual-selected' in JS


def test_board_uses_pico_bench_counts_only_in_manual_mode_and_real_faults_only():
    assert 'id="board-mode"' in HTML and 'id="ring-count-label"' in HTML
    assert 'r * 3 + c + 1' in JS and 'const need = 3 - r' in JS
    assert 'const n = counts ? counts[c] : null' in JS
    if not shutil.which("node"):
        pytest.skip("Node.js unavailable for pure frontend logic test")
    board_fn = re.search(r'function boardCounts\(st\) \{[\s\S]*?\n\}', JS)
    fault_fn = re.search(r'function picoFault\(st\) \{[\s\S]*?\n\}', JS)
    assert board_fn and fault_fn
    script = ('const assert=require("node:assert/strict"); let source="pico";\n' +
              board_fn.group() + '\n' + fault_fn.group() + '\n' +
              'const s={phase:"HOMING",counts:[0,0,0],manual_demo:{active:true,counts:[3,3,0]},' +
              'motion:{fault:false,fault_bits:0}};\n' +
              'assert.deepEqual(boardCounts(s),[3,3,0]);' +
              's.manual_demo.counts=[3,3,1];assert.deepEqual(boardCounts(s),[3,3,1]);' +
              'assert.equal(picoFault({...s,manual_demo_detail:{witness:"SENSOR_UNSTABLE"}}),false);' +
              'assert.equal(picoFault({...s,motion:{fault:true,fault_bits:4}}),true);' +
              's.manual_demo.active=false;assert.deepEqual(boardCounts(s),[0,0,0]);' +
              's.manual_demo.active=true;source="sim";assert.deepEqual(boardCounts(s),[0,0,0]);' +
              'source="pico";s.manual_demo.counts=[4,3,0];assert.equal(boardCounts(s),null);')
    result = subprocess.run(["node", "-e", script], capture_output=True, text=True)
    assert result.returncode == 0, result.stderr


def test_reset_test_button_is_live_only_and_shows_unverified_endpoint():
    for name in ("test-reset", "test-reset-stop", "test-reset-confirm", "ht-reset-test-ready",
                 "ht-reset-test-phase", "ht-reset-test-pulse"):
        assert f'id="{name}"' in HTML
    assert '"reset_test"' in JS and '"reset_stop"' in JS
    assert 'resetTest.ready !== true' in JS
    assert '600–999 µs EXPERIMENTAL' in JS
    for name in ('reset-cal-start', 'reset-step-down', 'reset-step-up', 'reset-cal-confirm'):
        assert f'id="{name}"' in HTML


def test_no_external_urls_in_frontend():
    for f in FE.rglob("*"):
        if f.suffix in {".html", ".js", ".css"}:
            text = f.read_text(encoding="utf-8")
            urls = [u for u in re.findall(r"https?://[^\s\"')]+", text)
                    if "www.w3.org/2000/svg" not in u]
            assert not urls, f"{f.name}: {urls}"
