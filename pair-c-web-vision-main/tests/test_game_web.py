"""PLAY tab: operator-started game, ONE player phone, Pico-owned counts (fake Pico serial)."""

import json
import time
import uuid

from fastapi.testclient import TestClient

from backend.app import create_app
from tests.test_hardware_test_web import RailPort, wait_for


class GamePort(RailPort):
    """Answers like the firmware's auto_rail game mode (counts live on the 'Pico')."""

    def __init__(self):
        super().__init__()
        self.state["auto_rail"] = dict(self.state["auto_rail"], position="UNKNOWN", direction_verified=True,
                                       game={"active": False, "counts": [0, 0, 0], "total": 0, "state": "NONE",
                                             "reason": "NONE", "seq": 0, "home_in_ms": 0, "per_column": 3})
        self.inbox.put(json.dumps(self.state))

    def _game(self, rail, reason, **changes):
        game = dict(rail["game"], reason=reason, seq=rail["game"]["seq"] + 1, **changes)
        game["total"] = sum(game["counts"])
        rail["game"] = game

    def write_line(self, line):
        if line in ("buzz win", "buzz lose"):
            self.sent.append(line)
            self.inbox.put("[CMD] buzzer %s requested (GP19 PWM)" % line.split()[1])
            return
        if line not in ("rail gamestart", "rail gamedrop", "rail gameend", "rail c1", "rail c2", "rail c3",
                        "rail manualhome"):
            return super().write_line(line)
        if line == "rail manualhome":
            super().write_line(line)
            self.state["auto_rail"]["position"] = "HOME"
            return
        self.sent.append(line)
        rail = dict(self.state["auto_rail"])
        game = rail["game"]
        if line == "rail gamestart":
            if rail.get("manual_ref_valid"):
                self._game(rail, "GAME_STARTED", active=True, state="PLAYING", counts=[0, 0, 0])
            else:
                self._game(rail, "GAME_START_REQUIRES_CONFIRMED_POSITION_USE_ADMIN")
        elif line == "rail gameend":
            self._game(rail, "GAME_ENDED", active=False, state="ENDED_BY_OPERATOR")
        elif line == "rail gamedrop":
            col = int(rail["position"][1]) if rail["position"] in ("C1", "C2", "C3") else 0
            if game["active"] and col and game["counts"][col - 1] < 3:
                counts = list(game["counts"]); counts[col - 1] += 1   # drop finishes at once here
                self._game(rail, "GAME_DROP_STARTED", counts=counts)
            else:
                self._game(rail, "GAME_DROP_REQUIRES_CARRIAGE_AT_A_COLUMN")
        else:
            col = int(line[-1])
            rail.update(phase="TIMED_DONE", reason="TIMED_RUN_COMPLETE_POSITION_UNVERIFIED", column=col,
                        move_id=rail["move_id"] + 1, result_seq=rail["result_seq"] + 1, position="C%d" % col)
        self.state = dict(self.state, auto_rail=rail)
        self.inbox.put(json.dumps(self.state))


def login(client):
    client.cookies.clear()
    assert client.post("/api/login", json={"code": "test"}).status_code == 200
    return client.cookies.get("pairc_session")


def use(client, token):
    client.cookies.clear()
    client.cookies.set("pairc_session", token)


def hw(client, action, **extra):
    return client.post("/api/hardware-test", json=dict(extra, action=action, request_id=str(uuid.uuid4())))


def play(client, action):
    return client.post("/api/game", json={"action": action, "request_id": str(uuid.uuid4())})


def test_operator_start_needs_confirmation_then_confirms_home_then_starts_game():
    port = GamePort()
    with TestClient(create_app(lambda: port, source="pico", access_code="test")) as client:
        login(client)
        wait_for(client, lambda s: "game" in ((s.get("state") or {}).get("auto_rail") or {}))
        denied = hw(client, "rail_game_start").json()
        assert denied["reason"] == "HOME_CLEAR_RAIL_AND_CUTOFF_CONFIRMATION_REQUIRED"
        assert "rail manualhome" not in port.sent and "rail gamestart" not in port.sent
        started = hw(client, "rail_game_start", confirmed_rail=True).json()
        assert started["accepted"] and started["reason"] == "GAME_STARTED" and started["status"] == "completed"
        assert port.sent.index("rail manualhome") < port.sent.index("rail gamestart")
        again = hw(client, "rail_game_start", confirmed_rail=True).json()
        assert again["reason"] == "GAME_ALREADY_ACTIVE_END_IT_FIRST" and port.sent.count("rail manualhome") == 1
        ended = hw(client, "rail_game_end").json()
        assert ended["accepted"] and ended["reason"] == "GAME_ENDED"


def test_exactly_one_player_phone_and_it_cannot_use_admin_routes():
    port = GamePort()
    with TestClient(create_app(lambda: port, source="pico", access_code="test")) as client:
        laptop = login(client)
        phone = login(client)
        wait_for(client, lambda s: "game" in ((s.get("state") or {}).get("auto_rail") or {}))
        use(client, phone)
        assert play(client, "c1").json()["reason"] == "NOT_THE_PLAYER_PHONE"
        assert client.post("/api/game/claim").json()["ok"] is True
        assert client.get("/api/game/me").json() == {"player": True, "held": True}
        assert client.get("/api/state").json()["player_lock"]["held"] is True
        assert play(client, "c1").json()["reason"] == "GAME_NOT_ACTIVE_ASK_THE_OPERATOR"
        assert "rail c1" not in port.sent
        assert hw(client, "rail_manual_home", confirmed_rail=True).json()["reason"] == "PLAYER_PHONE_USES_PLAY_TAB_ONLY"
        assert client.post("/api/game/release").json()["reason"] == "RELEASE_FROM_THE_OPERATOR_LAPTOP"

        use(client, laptop)
        assert client.post("/api/game/claim").status_code == 409
        assert play(client, "c1").json()["reason"] == "NOT_THE_PLAYER_PHONE"
        assert hw(client, "rail_game_start", confirmed_rail=True).json()["reason"] == "GAME_STARTED"

        use(client, phone)
        moved = play(client, "c2").json()     # covered by the operator's start confirmation
        assert moved["accepted"] and moved["reason"] == "TIMED_RUN_COMPLETE_POSITION_UNVERIFIED"
        wait_for(client, lambda s: s["state"]["auto_rail"]["position"] == "C2")
        assert play(client, "c2").json()["reason"] == "ALREADY_AT_THIS_COLUMN"
        for n in range(1, 4):
            client.app.state.bridge._hardware_last.clear()   # a real GP15 cycle takes ~7 s
            drop = play(client, "drop").json()
            assert drop["accepted"] and drop["reason"] == "GAME_DROP_STARTED" and drop["status"] == "accepted"
            wait_for(client, lambda s: s["state"]["auto_rail"]["game"]["counts"][1] == n)
        assert play(client, "c2").json()["reason"] == "COLUMN_FULL_CHOOSE_ANOTHER"
        assert play(client, "dance").status_code == 400
        assert port.sent.count("rail c2") == 1 and port.sent.count("rail gamedrop") == 3

        use(client, laptop)
        assert client.post("/api/game/release").json()["ok"] is True
        use(client, phone)
        assert client.get("/api/game/me").json() == {"player": False, "held": False}
        assert play(client, "drop").json()["reason"] == "NOT_THE_PLAYER_PHONE"


def test_player_logout_releases_the_lock():
    port = GamePort()
    with TestClient(create_app(lambda: port, source="pico", access_code="test")) as client:
        login(client)
        assert client.post("/api/game/claim").json()["ok"] is True
        client.post("/api/logout")
        login(client)
        assert client.get("/api/game/me").json() == {"player": False, "held": False}


def test_win_and_lose_tones_are_fixed_pico_commands():
    port = GamePort()
    with TestClient(create_app(lambda: port, source="pico", access_code="test")) as client:
        login(client)
        wait_for(client, lambda s: "auto_rail" in (s.get("state") or {}))
        for action, line in (("buzz_win", "buzz win"), ("buzz_lose", "buzz lose")):
            result = hw(client, action).json()
            assert result["status"] == "queued" and line in port.sent


def test_player_game_is_refused_in_the_simulator():
    with TestClient(create_app(lambda: GamePort(), source="sim", access_code="test")) as client:
        login(client)
        assert client.post("/api/game/claim").json()["ok"] is True
        assert play(client, "c1").json()["reason"] == "REAL_PICO_REQUIRED"


def test_player_play_waits_for_operator_home_then_starts_and_directs_the_round():
    """Phone PLAY: no confirmed position -> no Pico command, operator panel told; after the
    operator's HOME check the phone's PLAY starts the round, then column -> DROP."""
    port = GamePort()
    with TestClient(create_app(lambda: port, source="pico", access_code="test")) as client:
        laptop = login(client)
        phone = login(client)
        wait_for(client, lambda s: "game" in ((s.get("state") or {}).get("auto_rail") or {}))
        use(client, phone)
        assert client.post("/api/game/claim").json()["ok"] is True
        refused = play(client, "start").json()
        assert refused["accepted"] is False and refused["reason"] == "ASK_THE_OPERATOR_TO_CONFIRM_HOME"
        assert "rail gamestart" not in port.sent
        assert client.get("/api/state").json()["player_lock"]["waiting"] is True

        use(client, laptop)    # operator: carriage checked at HOME (the existing ADMIN confirmation)
        assert hw(client, "rail_manual_home", confirmed_rail=True).json()["accepted"]
        wait_for(client, lambda s: s["state"]["auto_rail"].get("manual_ref_valid") is True)

        use(client, phone)
        client.app.state.bridge._hardware_last.clear()
        started = play(client, "start").json()
        assert started["accepted"] and started["reason"] == "GAME_STARTED"
        assert port.sent.count("rail gamestart") == 1 and "rail manualhome" in port.sent
        snap = wait_for(client, lambda s: s["state"]["auto_rail"]["game"]["active"] is True)
        assert client.get("/api/state").json()["player_lock"]["waiting"] is False
        client.app.state.bridge._hardware_last.clear()
        assert play(client, "start").json()["reason"] == "GAME_ALREADY_ACTIVE"
        assert port.sent.count("rail gamestart") == 1

        assert play(client, "c1").json()["accepted"]
        wait_for(client, lambda s: s["state"]["auto_rail"]["position"] == "C1")
        client.app.state.bridge._hardware_last.clear()
        drop = play(client, "drop").json()
        assert drop["accepted"] and drop["reason"] == "GAME_DROP_STARTED"
        wait_for(client, lambda s: s["state"]["auto_rail"]["game"]["counts"][0] == 1)


def test_player_play_never_skips_the_operator_confirmation_for_the_admin_route():
    port = GamePort()
    with TestClient(create_app(lambda: port, source="pico", access_code="test")) as client:
        login(client)
        wait_for(client, lambda s: "game" in ((s.get("state") or {}).get("auto_rail") or {}))
        # The operator route still needs the HOME / clear rail / 12 V cutoff box.
        assert hw(client, "rail_game_start").json()["reason"] == "HOME_CLEAR_RAIL_AND_CUTOFF_CONFIRMATION_REQUIRED"
        # A non-player session cannot use the PLAY route at all.
        assert play(client, "start").json()["reason"] == "NOT_THE_PLAYER_PHONE"
        assert "rail gamestart" not in port.sent


# ------------------------------------------------------------------ end of round: camera check, result page, Clear Puzzle
class RoundPort(GamePort):
    """GamePort + the reset servo cycle (as ResetTestPort, finishing at once) + finish_round() = 9/9 and HOME."""

    def __init__(self):
        super().__init__()
        self.state["reset_test"] = {"ready": True, "verified": True, "phase": "IDLE", "pwm_active": False,
                                    "pulse_us": 1150, "closed_us": 1150, "requested_open_us": 500,
                                    "hold_ms": 6000, "seq": 0}
        self.inbox.put(json.dumps(self.state))

    def finish_round(self):
        rail = dict(self.state["auto_rail"], phase="TIMED_DONE", position="HOME", column=0, manual_ref_valid=True)
        rail["game"] = dict(rail["game"], active=False, state="COMPLETE_HOME_ESTIMATED",
                            reason="GAME_COMPLETE_HOME_RUN_DONE", counts=[3, 3, 3], total=9, seq=rail["game"]["seq"] + 1)
        self.state = dict(self.state, auto_rail=rail)
        self.inbox.put(json.dumps(self.state))

    def _reset_report(self, phase, reason):
        d = dict(self.state["reset_test"], phase=phase, seq=self.state["reset_test"]["seq"] + 1)
        self.state = dict(self.state, reset_test=d)
        self.inbox.put(json.dumps(self.state))
        self.inbox.put(f"[RESET-TEST] seq={d['seq']} cmd=113 ACCEPTED phase={phase} reason={reason} "
                       f"GP14_PWM=ACTIVE pulse={d['pulse_us']}us ready=1 verified=1")

    def write_line(self, line):
        if line != "rservo demo start":
            return super().write_line(line)
        self.sent.append(line)
        self._reset_report("STARTED", "STARTED_AT_CLOSED_1150")
        for phase in ("OPENING", "OPEN", "HOLDING", "CLOSING"):
            self._reset_report(phase, phase)
        self._reset_report("COMPLETED", "COMPLETED")


def sent_soon(port, line):
    for _ in range(150):
        if line in port.sent:
            return True
        time.sleep(0.02)
    return False


def round_app(port, checker):
    return TestClient(create_app(lambda: port, source="pico", access_code="test", game_checker=checker))


def test_round_end_checks_with_the_camera_once_then_phone_play_again_clears_and_starts():
    port = RoundPort()
    checks = []

    def checker(tag):
        checks.append(tag)
        return {"result": "valid", "reason": "all 9 cards match", "wrong_cells": [], "mirrored": False, "verified": False}
    with round_app(port, checker) as client:
        laptop = login(client)
        phone = login(client)
        wait_for(client, lambda s: "game" in ((s.get("state") or {}).get("auto_rail") or {}))
        use(client, phone)
        assert client.post("/api/game/claim").json()["ok"] is True
        assert play(client, "again").json()["reason"] == "PUZZLE_CHECK_NOT_FINISHED"     # no round finished yet
        assert "rservo demo start" not in port.sent

        port.finish_round()
        snap = wait_for(client, lambda s: s["game_check"]["state"] == "DONE")
        gc = snap["game_check"]
        assert gc["result"] == "valid" and gc["round"] == 1 and gc["verified"] is False and checks == ["game1"]
        assert sent_soon(port, "buzz win") and "buzz lose" not in port.sent            # the fixed Pico win tone
        wait_for(client, lambda s: s["game_check"]["tone"] == "win")
        assert client.get("/api/camera.jpg").status_code == 403                         # phone: never the camera
        assert client.post("/api/game/check").status_code == 403

        again = play(client, "again").json()
        assert again["accepted"] and again["reason"] == "GAME_STARTED", again
        assert port.sent.index("rservo demo start") < port.sent.index("rail gamestart")
        snap = wait_for(client, lambda s: s["state"]["auto_rail"]["game"]["active"] is True)
        assert snap["game_check"]["state"] == "IDLE" and snap["game_check"]["clear"] == "NOT_STARTED"
        assert checks == ["game1"]                                                       # one check per round

        port.finish_round()                                                              # round 2
        wait_for(client, lambda s: s["game_check"]["state"] == "DONE" and s["game_check"]["round"] == 2)
        assert checks == ["game1", "game2"]
        use(client, laptop)
        assert client.get("/api/camera.jpg").status_code == 404                          # no live camera in tests


def test_wrong_puzzle_try_again_laptop_clear_needs_the_tick_then_play_again_only_starts():
    port = RoundPort()
    with round_app(port, lambda tag: {"result": "invalid", "reason": "cells 2, 5 wrong", "wrong_cells": [5, 2],
                                      "mirrored": True, "verified": True}) as client:
        laptop = login(client)
        phone = login(client)
        wait_for(client, lambda s: "game" in ((s.get("state") or {}).get("auto_rail") or {}))
        use(client, phone)
        client.post("/api/game/claim")
        port.finish_round()
        gc = wait_for(client, lambda s: s["game_check"]["state"] == "DONE")["game_check"]
        assert gc["result"] == "invalid" and gc["wrong_cells"] == [2, 5] and gc["mirrored"] is True
        assert sent_soon(port, "buzz lose") and "buzz win" not in port.sent
        assert client.post("/api/game/clear", json={"request_id": str(uuid.uuid4()),
                                                    "confirmed_gate": True}).json()["reason"] == "LAPTOP_ONLY"

        use(client, laptop)
        no_tick = client.post("/api/game/clear", json={"request_id": str(uuid.uuid4())}).json()
        assert no_tick["reason"] == "GATE_CLEAR_AND_HOME_CONFIRMATION_REQUIRED" and "rservo demo start" not in port.sent
        cleared = client.post("/api/game/clear", json={"request_id": str(uuid.uuid4()), "confirmed_gate": True}).json()
        assert cleared["accepted"] and cleared["reason"] == "PUZZLE_CLEARED", cleared
        assert client.get("/api/state").json()["game_check"]["clear"] == "DONE"
        assert client.post("/api/game/check").json()["reason"] == "PUZZLE_ALREADY_CLEARED"

        use(client, phone)
        again = play(client, "again").json()
        assert again["accepted"] and again["reason"] == "GAME_STARTED"
        assert port.sent.count("rservo demo start") == 1                                 # already cleared: no 2nd cycle


def test_camera_error_sends_no_tone_and_the_laptop_can_check_again():
    port = RoundPort()
    answers = [{"result": "error", "reason": "card 4 hidden by glare"},
               {"result": "valid", "reason": "all 9", "verified": True}]
    with round_app(port, lambda tag: answers.pop(0)) as client:
        login(client)
        wait_for(client, lambda s: "game" in ((s.get("state") or {}).get("auto_rail") or {}))
        assert client.post("/api/game/check").json()["reason"] == "ROUND_NOT_COMPLETE"
        port.finish_round()
        gc = wait_for(client, lambda s: s["game_check"]["state"] == "DONE")["game_check"]
        assert gc["result"] == "error" and gc["tone"] is None
        assert client.post("/api/game/check").json()["accepted"] is True
        gc = wait_for(client, lambda s: s["game_check"]["result"] == "valid")["game_check"]
        assert gc["round"] == 2 and sent_soon(port, "buzz win") and "buzz lose" not in port.sent


def test_without_a_camera_the_round_result_is_error_never_valid():
    port = RoundPort()
    with TestClient(create_app(lambda: port, source="pico", access_code="test")) as client:
        login(client)
        wait_for(client, lambda s: "game" in ((s.get("state") or {}).get("auto_rail") or {}))
        port.finish_round()
        gc = wait_for(client, lambda s: s["game_check"]["state"] == "DONE")["game_check"]
        assert gc["result"] == "error" and "camera is off" in gc["reason"] and gc["camera"] is False
        time.sleep(0.2)
        assert "buzz win" not in port.sent and "buzz lose" not in port.sent


def test_clear_puzzle_keeps_the_reset_interlock():
    port = RoundPort()
    with round_app(port, lambda tag: {"result": "valid", "reason": "ok"}) as client:
        login(client)
        wait_for(client, lambda s: "game" in ((s.get("state") or {}).get("auto_rail") or {}))
        port.finish_round()
        wait_for(client, lambda s: s["game_check"]["state"] == "DONE")
        sent_soon(port, "buzz win")
        port.state["motion"] = dict(port.state["motion"], gp18_high=True)               # far-LEFT switch open
        port.inbox.put(json.dumps(port.state))
        wait_for(client, lambda s: s["state"]["motion"]["gp18_high"] is True)
        r = client.post("/api/game/clear", json={"request_id": str(uuid.uuid4()), "confirmed_gate": True}).json()
        assert r["accepted"] is False and r["reason"] == "RESET_TEST_SAFETY_INTERLOCK" and "rservo demo start" not in port.sent
        assert client.get("/api/state").json()["game_check"]["clear"] == "FAILED"
