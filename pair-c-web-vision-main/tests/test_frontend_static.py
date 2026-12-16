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
              's.auto_rail={subsystem_mode:true};assert.deepEqual(boardCounts(s),[3,3,1]);' +
              's.auto_rail.subsystem_mode=false;' +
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
    assert '500–999 µs EXPERIMENTAL' in JS
    for name in ('reset-cal-start', 'reset-step-down', 'reset-step-up', 'reset-cal-confirm'):
        assert f'id="{name}"' in HTML


def test_attached_carriage_jog_is_hold_to_run_with_pico_telemetry():
    for name in ('jog-a', 'jog-b', 'jog-stop', 'jog-duty', 'jog-confirm',
                 'jog-pwm', 'jog-sonar', 'jog-start-end', 'jog-delta', 'jog-gp18', 'jog-result'):
        assert f'id="{name}"' in HTML
    assert 'fetch("/api/jog"' in JS
    assert 'pointerdown' in JS and 'pointerup' in JS and 'pointercancel' in JS
    assert 'visibilitychange' in JS and 'pagehide' in JS
    assert 'action === "stop"' in JS and '"renew"' in JS
    assert 'st?.manual_jog' in JS and 'jog.delta_cm' in JS


def test_integrated_auto_subsystem_controls_and_authoritative_bench_board():
    for name in ('sub-arm', 'sub-c1', 'sub-c2', 'sub-c3', 'sub-sequence',
                 'sub-full', 'sub-stop', 'sub-phase', 'sub-drop', 'sub-reason'):
        assert f'id="{name}"' in HTML
    assert 'st.auto_rail?.subsystem_mode === true' in JS
    assert 'st?.auto_rail?.subsystem_mode === true' in JS
    assert 'AUTO SUBSYSTEM' in JS
    assert '"sub_c2"' in JS and '"sub_stop"' in JS
    assert 'm.direction > 0 ? "1 RIGHT" : "0 LEFT"' in JS


def test_time_assist_shows_real_sonar_separately_from_estimate_and_calibration():
    for name in ('rail-cal-guide', 'rail-cal-save', 'rail-cal-eligibility',
                 'rail-time-position', 'rail-time-plan', 'rail-calibration'):
        assert f'id="{name}"' in HTML
    assert '"rail_calibrate"' in JS and '"rail_cal_save"' in JS
    assert 'estimated_time_position_cm' in JS and 'm.sonar_filtered_cm' in JS
    assert 'unverified estimate' in JS and 'SAVED FLASH' in JS
    assert '"rail-reference", "rail_manual_home"' in JS
    assert 'Only the timed PWM run completed' in JS
    assert 'DROP remains blocked' in JS
    for name in ('rail-manual-c1', 'rail-manual-c2', 'rail-manual-c3',
                 'rail-column-confirm', 'rail-plan-preview'):
        assert f'id="{name}"' in HTML
    assert 'POSITIONING MODE: TIMED' in HTML
    assert 'ULTRASONIC: LIVE MONITORING ONLY' in HTML
    # Route times come from the firmware's timing model, never recomputed in the page.
    assert 'Array.isArray(rail.route_ms)' in JS and 'rail.route_block' in JS
    assert 'baseMilliseconds: milliseconds - adjustment' in JS
    assert 'id="rail-timed-readiness"' in HTML and '"AUTO C" + c' in JS
    assert 'GP18 AUTO-RETURN: ' in JS and 'fault stays latched until you clear it' in JS
    assert 'lastTimedTerminalKey' in JS and '$("rail-home-confirm").checked = false' in JS
    assert 'base " + plan.baseMilliseconds + " ms " + plan.adjustmentText' in JS
    assert 'adjustment < 0 ? "− " + (-adjustment)' in JS   # C3->C2 correction is negative
    # LEFT RETREAT = firmware limit seek (rail seek) from the known position.
    assert 'rail.seek_ms' in JS and 'rail.seek_block' in JS and 'id="rail-retreat-reason"' in HTML
    assert 'LEFT RETREAT · FIND GP18 → HOME' in HTML
    assert '$("rail-retreat-confirm").checked && $("rail-confirm").checked' in JS
    assert 'id="rail-reverse-c2"' in HTML and 'id="rail-reverse-confirm"' in HTML
    assert '["rail-reverse-c2", "rail_reverse_c2"]' in JS
    assert 'Independent HOME-end motor cutoff not verified' in JS
    for field in ('planned_travel_cm', 'planned_cruise_ms', 'planned_approach_ms',
                  'planned_ramp_ms', 'watchdog_ms', 'approach_profile_used'):
        assert field in JS
    assert 'requestedFullRoute && railMissing.length' in JS
    assert 'filtered >= 2.00 && filtered <= 2.30' in JS
    assert 'HOME accepted 2.00–2.30 cm' in HTML


def test_no_external_urls_in_frontend():
    for f in FE.rglob("*"):
        if f.suffix in {".html", ".js", ".css"}:
            text = f.read_text(encoding="utf-8")
            urls = [u for u in re.findall(r"https?://[^\s\"')]+", text)
                    if "www.w3.org/2000/svg" not in u]
            assert not urls, f"{f.name}: {urls}"


PLAY_JS = (FE / "play.js").read_text(encoding="utf-8")


def test_play_tab_ids_exist_and_play_js_never_sends_on_websocket():
    used = set(re.findall(r'\$\("([\w-]+)"\)', PLAY_JS))
    have = set(re.findall(r'\bid="([\w-]+)"', HTML))
    assert used and not (used - have), f"missing in index.html: {sorted(used - have)}"
    assert ".send(" not in PLAY_JS and "ws.send" not in PLAY_JS
    assert '<script src="play.js"></script>' in HTML and 'id="view-play"' in HTML
    assert 'id="tab-play"' in HTML and 'id="tab-admin"' in HTML


def test_play_tab_only_asks_the_pico_and_shows_the_homing_warning():
    assert 'fetch("/api/game"' in PLAY_JS and 'fetch("/api/game/claim"' in PLAY_JS
    assert "BE CAREFUL!<br>THE RAIL IS COMING HOME" in HTML
    assert "game.counts" in PLAY_JS and "home_in_ms" in PLAY_JS
    assert 'id="tab-admin"' in HTML and '$("tab-admin").hidden = isPlayer' in PLAY_JS
    # The round result comes only from the backend's camera check (snap.game_check), never from the counts.
    assert "snap.game_check" in PLAY_JS and "verification is coming soon" not in HTML


def test_request_ids_work_on_a_phone_over_plain_http():
    # crypto.randomUUID() is undefined outside https/localhost: admin buttons on a phone at
    # http://<laptop-ip>:8000 threw before sending. Only the guarded helpers may call it.
    play = (FE / "play.js").read_text(encoding="utf-8")
    for name, src, helper in (("app.js", JS, "adminRequestId"), ("play.js", play, "newRequestId")):
        body = re.search(r"function %s\(\) \{.*?\n\}" % helper, src, re.S)
        assert body and "getRandomValues" in body.group(0), name
        outside = src.replace(body.group(0), "")
        assert "crypto.randomUUID()" not in outside, name


def test_play_flow_play_button_column_question_and_drop_only_at_a_column():
    play_js = (FE / "play.js").read_text(encoding="utf-8")
    for el in ('id="play-start"', 'id="play-pick"', 'id="play-again"', 'id="play-again-msg"', 'id="play-drop"'):
        assert el in HTML
    assert ">PLAY</button>" in HTML and "PRESS START" not in HTML
    assert 'sendPlay(kind === "again" ? "again" : "start")' in play_js
    assert "Which column do we need?" in play_js
    # DROP is shown only when the carriage rests at a column with room.
    assert '$("play-drop").hidden = !isPlayer || !(hereCol && hereCount < per);' in play_js
    # Waiting for the operator never starts the round from the browser.
    assert "player_lock.waiting" in play_js
    for i in re.findall(r'\$\("([\w-]+)"\)', play_js):
        assert 'id="%s"' % i in HTML, i


def test_result_page_play_again_clears_and_camera_is_laptop_only():
    play_js = (FE / "play.js").read_text(encoding="utf-8")
    for el in ('id="play-result-cells"', 'id="play-cam"', 'id="op-clear"', 'id="op-clear-confirm"', 'id="op-recheck"'):
        assert el in HTML
    assert "Picture check: the camera verification is coming soon." not in HTML
    assert 'pressPlay("again")' in play_js and "CONGRATULATIONS!" in play_js and "SO CLOSE!" in play_js
    assert 'camShow(shown && !isPlayer' in play_js                  # the phone never loads /api/camera.jpg
    assert 'confirmed_gate: $("op-clear-confirm").checked' in play_js
