"""Hardware test buttons use fixed real-Pico commands and genuine serial replies."""

import json
import queue
import time
import uuid
import pytest

from fastapi.testclient import TestClient

from backend.app import create_app
from backend.pico_bridge import hardware_result_deadline_s
from backend.sim_pico import SimPico


def test_supervised_rail_result_deadline_outlasts_firmware_move_and_keeps_other_routes_bounded():
    assert hardware_result_deadline_s("rail_c1") == 36.0
    assert hardware_result_deadline_s("rail_c2") == 36.0
    assert hardware_result_deadline_s("rail_c3") == 36.0
    assert hardware_result_deadline_s("rail_home") == 36.0
    assert hardware_result_deadline_s("rail_full") == 70.0


class BenchPort:
    def __init__(self):
        self.inbox = queue.Queue()
        self.sent = []
        self.drop_refusal = False
        self.inbox.put('{"type":"hello","proto":1,"board":"pico_w","boot_id":71,"fw":"team71-ms3-rtos","bench_proto":2}')
        self.state = {"type": "state", "proto": 1, "boot_id": 71, "phase": "HOMING",
                                   "selected_column": 0, "counts": [0, 0, 0], "total": 0,
                                   "col_enabled": [False] * 3, "drop_enabled": False,
                                   "confirm_enabled": False, "start_over_enabled": False,
                                   "motion": {"moving": False, "fault": False, "pwm_pct": 0,
                                              "gp18_high": False, "sonar_valid": True,
                                              "bench_level": 0, "bench_completed_level": 0, "bench_result_seq": 0,
                                              "sonar_raw_cm": 2.33, "sonar_filtered_cm": 2.35,
                                              "sonar_age_ms": 40, "distance_cm": None}}
        self.inbox.put(json.dumps(self.state))

    def read_line(self, timeout):
        try:
            return self.inbox.get(timeout=timeout)
        except queue.Empty:
            return None

    def write_line(self, line):
        self.sent.append(line)
        if line == "telemetry on":
            return
        if line == "motion status":
            self.inbox.put(" marks=0x0/0x7 nominal_match=0; motor interlocks direction=0 end_protection=0 sonar_targets=0")
            self.inbox.put("configured ABSOLUTE echoes: HOME=2.30 C1=2.90 C2=9.90 C3=16.20 cm; HOME/C1 auto=BLOCKED")
            self.inbox.put("status: gates_closed=0 wifi=0 link=1 buzzer_hw=ENABLED")
        elif line == "buzz test":
            self.inbox.put("[CMD] buzzer test requested (GP19 PWM)")
        elif line == "dservo test":
            self.inbox.put("[DSERVO] command queued; waiting for actuator result")
            self.inbox.put("[DSERVO] SG90 GP15 test: " +
                           ("refused: a gate is not CLOSED" if self.drop_refusal else "test started") +
                           " | GP15=1000us | ARMED")
        elif line == "rservo status":
            self.inbox.put("[RSERVO] GP14 PWM=OFF SIO=LOW | logic gate=CLOSED (physical position unmeasured) test=IDLE last pulse=0us")
            self.inbox.put("[RSERVO] calibration=UNARMED active=0 marks closed=0 open=0")
        else:
            raise AssertionError("unexpected serial command: " + line)

    def close(self):
        pass


def wait_for(client, predicate):
    for _ in range(100):
        state = client.get("/api/state").json()
        if predicate(state):
            return state
        time.sleep(0.02)
    raise AssertionError("state did not arrive")


def post(client, action, request_id=None):
    return client.post("/api/hardware-test", json={"action": action,
                                                    "request_id": request_id or str(uuid.uuid4())})


def test_real_homing_sonar_safety_and_three_bench_commands():
    port = BenchPort()
    with TestClient(create_app(lambda: port, source="pico", access_code="test", link_name="COM6")) as client:
        assert client.get("/api/hardware-test").status_code == 404
        assert post(client, "buzzer").status_code == 401
        assert client.post("/api/login", json={"code": "test"}).status_code == 200
        state = wait_for(client, lambda s: s["connected"] and s["motor_safety"] is not None)
        assert state["source"] == "pico" and state["phase_text"] == "HOMING — Position setup required"
        assert state["state"]["motion"]["sonar_filtered_cm"] == 2.35
        assert state["state"]["motion"]["distance_cm"] is None
        changed = dict(port.state, motion=dict(port.state["motion"],
                                               sonar_raw_cm=9.88, sonar_filtered_cm=9.91))
        port.inbox.put(json.dumps(changed))
        state = wait_for(client, lambda s: (s["state"] or {}).get("motion", {}).get("sonar_filtered_cm") == 9.91)
        assert state["state"]["motion"]["sonar_raw_cm"] == 9.88
        assert state["motor_safety"]["direction_verified"] is False
        assert state["motor_safety"]["end_protection_verified"] is False
        assert state["motor_safety"]["sonar_targets_verified"] is False
        assert state["motor_safety"]["gates_closed"] is False
        assert state["camera_readiness"] == "DISABLED"

        rid = str(uuid.uuid4())
        buzz = post(client, "buzzer", rid).json()
        assert buzz["accepted"] and buzz["status"] == "queued"
        assert post(client, "buzzer", rid).json() == buzz
        assert post(client, "buzzer").json()["reason"] == "RATE_LIMIT"
        drop = post(client, "drop").json()
        assert drop["accepted"] and drop["status"] == "accepted"
        port.inbox.put("[DSERVO] SG90 GP15 test: test done (OPEN -> hold -> CLOSED by travel-time estimate, not measured) | GP15=2000us | ARMED")
        state = wait_for(client, lambda s: (s["last_hardware_test"] or {}).get("status") == "completed")
        assert state["last_hardware_test"]["reason"] == "CYCLE_REPORTED_DONE"
        assert post(client, "drop").json()["reason"] == "RATE_LIMIT"
        reset = post(client, "reset_status").json()
        assert reset["accepted"] and reset["status"] == "completed"
        state = wait_for(client, lambda s: (s["reset_status"] or {}).get("calibration") == "UNARMED")
        assert state["reset_status"]["pwm"] == "OFF"
        assert port.sent.count("buzz test") == 1 and port.sent.count("dservo test") == 1
        assert port.sent.count("rservo status") == 1
        assert not any("motor" in line and line != "motion status" for line in port.sent)


def test_pico_drop_refusal_is_not_reported_as_success():
    port = BenchPort()
    port.drop_refusal = True
    with TestClient(create_app(lambda: port, source="pico", access_code="test")) as client:
        client.post("/api/login", json={"code": "test"})
        wait_for(client, lambda s: s["control_ready"])
        result = post(client, "drop").json()
        assert result["accepted"] is False
        assert result["status"] == "refused"
        assert "gate is not CLOSED" in result["detail"]
        assert port.sent.count("dservo test") == 1


def test_allowlist_origin_and_simulator_separation():
    port = BenchPort()
    with TestClient(create_app(lambda: port, source="pico", access_code="test")) as client:
        client.post("/api/login", json={"code": "test"})
        assert post(client, "motor on").status_code == 400
        assert client.post("/api/hardware-test", json={"action": "buzzer", "request_id": str(uuid.uuid4())},
                           headers={"Origin": "https://untrusted.example"}).status_code == 403
        assert "buzz test" not in port.sent
    with TestClient(create_app(lambda: SimPico(interactive=True, seed=1),
                               source="sim", access_code="test")) as client:
        client.post("/api/login", json={"code": "test"})
        assert post(client, "buzzer").json()["reason"] == "LIVE_PICO_REQUIRED"


class MotorBenchPort(BenchPort):
    def write_line(self, line):
        if not line.startswith("motor bench "):
            return super().write_line(line)
        self.sent.append(line)
        if line == "motor bench status":
            self.inbox.put("[MOTOR-BENCH] STATUS armed=0 running=0 level=0 completed_level=0 GP17=0 PWM=0% GP18=0 faults=0x0")
        elif line.startswith("motor bench arm unloaded"):
            level = int(line.rsplit(" ", 1)[-1]) if line[-1].isdigit() else 1
            self.state = dict(self.state, motion=dict(self.state["motion"], bench_armed=True,
                                                     bench_level=level, bench_running=False))
            self.inbox.put(json.dumps(self.state))
            self.inbox.put(f"[MOTOR-BENCH] ARMED level={level} GP17=-1 requested={level*10}% duration={150 if level==1 else 250 if level==2 else 300}ms actual_pwm=0%")
        elif line in ("motor bench a", "motor bench b"):
            letter = line[-1].upper()
            level = self.state["motion"]["bench_level"]
            duration = 150 if level == 1 else 250 if level == 2 else 300
            self.state = dict(self.state, motion=dict(self.state["motion"], bench_armed=False, bench_running=True,
                                                       bench_dir=0 if letter == "A" else 1, pwm_pct=level*10))
            self.inbox.put(json.dumps(self.state))
            self.inbox.put(f"[MOTOR-BENCH] STARTED_{letter} level={level} GP17={0 if letter=='A' else 1} requested={level*10}% duration={duration}ms actual_pwm={level*10}%")
            self.state = dict(self.state, motion=dict(self.state["motion"], bench_running=False, pwm_pct=0,
                                                       bench_completed_level=level,
                                                       bench_result_seq=self.state["motion"]["bench_result_seq"]+2))
            self.inbox.put(f"[MOTOR-BENCH] COMPLETED level={level} GP17=-1 requested={level*10}% duration={duration}ms actual_pwm=0%")
            self.inbox.put(json.dumps(self.state))
        elif line == "motor bench stop":
            self.inbox.put("[MOTOR-BENCH] STOPPED level=1 GP17=-1 requested=10% duration=150ms actual_pwm=0%")
        else:
            raise AssertionError("unexpected motor command: " + line)


class RailPort(BenchPort):
    def __init__(self):
        super().__init__()
        self.rail_ready = False
        self.state["auto_rail"] = {"phase": "IDLE", "column": 0, "result_seq": 0, "move_id": 0,
                                   "reason": "IDLE", "limit_mode": "SINGLE_FAR_LIMIT",
                                   "home_witnessed": False, "manual_home_confirmed": False,
                                   "manual_ref_valid": False, "manual_ref_column": 0,
                                   "home_limit_installed": False,
                                   "direction_verified": False, "end_verified": False,
                                   "targets_verified": False, "coast_verified": False,
                                   "calibration": [[0, 0, 0, 0] for _ in range(4)]}
        self.inbox.put(json.dumps(self.state))

    def write_line(self, line):
        if not line.startswith(("rail ", "sub ")):
            return super().write_line(line)
        self.sent.append(line)
        rail = dict(self.state["auto_rail"])
        rail["result_seq"] += 1
        if line in ("rail arm", "sub arm"):
            limited = line == "rail arm" and (rail.get("home_witnessed") or rail.get("manual_ref_valid")) and not self.rail_ready
            rail.update(phase="ARMED" if self.rail_ready or limited else "REFUSED",
                        left_only=bool(limited), timed_only=bool(rail.get("manual_ref_valid")),
                        reason="ARMED_ONE_MOVE_10S" if self.rail_ready else
                               "ARMED_MANUAL_REFERENCE_TIMED_MODE" if rail.get("manual_ref_valid") else
                               "ARMED_SUPERVISED_LEFT_ONLY_C1_C2" if limited else "HOME_WITNESS_REQUIRED")
        elif line == "rail reference":
            rail.update(phase="IDLE", reason="HOME_WITNESSED_SONAR_ONLY",
                        home_witnessed=True, home_ref_cm=2.30)
        elif line == "rail manualhome":
            rail.update(phase="IDLE", reason="MANUAL_HOME_OPERATOR_CONFIRMED_POSITION_UNVERIFIED",
                        manual_home_confirmed=True, manual_ref_valid=True,
                        manual_ref_column=0, home_witnessed=False, home_ref_cm=2.30)
        elif line in ("rail manualc1", "rail manualc2", "rail manualc3"):
            rail.update(phase="IDLE", reason="MANUAL_COLUMN_OPERATOR_CONFIRMED_POSITION_UNVERIFIED",
                        manual_home_confirmed=False, manual_ref_valid=True,
                        manual_ref_column=int(line[-1]), home_witnessed=False)
        elif line in ("rail calapproach", "rail calcruise"):
            rail.update(phase="IDLE", reason="APPROACH_SPEED_CAPTURED_FROM_SETTLED_JOG" if
                        line == "rail calapproach" else "CRUISE_SPEED_CAPTURED_FROM_SETTLED_JOG")
        elif line == "rail calibrate":
            rail.update(phase="IDLE", reason="GUIDED_CALIBRATION_ARMED_NO_MOTOR_COMMAND",
                        calibration_armed=True, calibration_reason="WAITING_FOR_PROTECTED_CENTRAL_JOG")
        elif line == "rail calsave":
            if any(c[3] == 1 for c in rail.get("calibration", [])):
                rail.update(phase="IDLE", reason="MEASURED_CALIBRATION_SAVED_FLASH", calibration_saved=True)
            else:
                rail.update(phase="REFUSED", reason="CAL_SAVE_NO_VALID_MEASUREMENT")
        elif line in ("rail stop", "sub stop"):
            rail.update(phase="STOPPED", reason="STOP_COMMAND_FROM_LINK")
        elif line == "rail reversec2 confirmed":
            rail.update(phase="TIMED_MOVING", reason="REVERSE_C2_EQUAL_TIME_STARTED_POSITION_UNVERIFIED",
                        column=0, move_id=rail["move_id"] + 1, target_cm=2.30,
                        planned_motor_on_ms=rail["last_home_c2_on_ms"], move_dir_gp17=1)
        elif (line in ("rail c1", "rail c2") and
              (self.rail_ready or rail.get("left_only") or rail.get("manual_ref_valid"))) or \
             (line == "sub c2" and self.rail_ready):
            col = 1 if line == "rail c1" else 2
            rail.update(phase="TIMED_MOVING" if rail.get("timed_only") else "MOVING",
                        reason="TIMED_MOTOR_ON_POSITION_UNVERIFIED" if rail.get("timed_only") else "STARTED_SONAR_FEEDBACK", column=col,
                        move_id=rail["move_id"] + 1,
                        target_cm=2.9 if col == 1 else 9.9, tolerance_cm=0.1 if col == 1 else 0.5,
                        subsystem_mode=line.startswith("sub "))
        elif line == "rail seek" and rail.get("manual_ref_valid"):
            # Simulated LEFT RETREAT that reaches GP18 at once; the Pico then returns HOME itself.
            rail.update(phase="FAULT", reason="LIMIT_SEEK_GP18_REACHED_RETURN_PENDING",
                        column=3, move_id=rail["move_id"] + 1, manual_ref_valid=False,
                        gp18_return={"state": "PENDING", "trip_at": "PAST_C3", "past_c3_ms": 2000,
                                     "return_ms": 31207, "pending": True, "running": False})
        else:
            rail.update(phase="REFUSED", reason="ARM_REQUIRED_OR_BUSY")
        self.state = dict(self.state, auto_rail=rail)
        self.inbox.put(json.dumps(self.state))


def test_time_calibration_requires_settled_real_jog_and_pico_acknowledgment():
    port = RailPort()
    with TestClient(create_app(lambda: port, source="pico", access_code="test")) as client:
        client.post("/api/login", json={"code": "test"})
        wait_for(client, lambda s: "auto_rail" in (s.get("state") or {}))
        req = {"action": "rail_cal_approach", "request_id": str(uuid.uuid4())}
        assert client.post("/api/hardware-test", json=req).json()["reason"] == \
            "PROTECTED_CENTRAL_JOG_CONFIRMATION_REQUIRED"
        req["confirmed_rail"] = True
        req["request_id"] = str(uuid.uuid4())
        assert client.post("/api/hardware-test", json=req).json()["reason"] == \
            "SETTLED_PROTECTED_JOG_REQUIRED"
        assert "rail calapproach" not in port.sent
        port.state = dict(port.state, manual_jog={"phase": "STOPPED", "motor_on_ms": 650,
                                                  "dir_level": 0, "start_cm": 8.0, "end_cm": 8.8})
        port.inbox.put(json.dumps(port.state))
        wait_for(client, lambda s: (s.get("state") or {}).get("manual_jog", {}).get("phase") == "STOPPED")
        req["request_id"] = str(uuid.uuid4())
        result = client.post("/api/hardware-test", json=req).json()
        assert result["status"] == "completed" and result["source"] == "PICO_STATE"
        assert result["reason"] == "APPROACH_SPEED_CAPTURED_FROM_SETTLED_JOG"
        assert port.sent.count("rail calapproach") == 1


def test_guided_calibration_arms_once_and_save_requires_real_pico_ack():
    port = RailPort()
    with TestClient(create_app(lambda: port, source="pico", access_code="test")) as client:
        client.post("/api/login", json={"code": "test"})
        wait_for(client, lambda s: "auto_rail" in (s.get("state") or {}))
        req = {"action": "rail_calibrate", "request_id": str(uuid.uuid4())}
        assert client.post("/api/hardware-test", json=req).json()["reason"] == \
            "PROTECTED_CENTRAL_JOG_CONFIRMATION_REQUIRED"
        req["confirmed_rail"] = True
        req["request_id"] = str(uuid.uuid4())
        result = client.post("/api/hardware-test", json=req).json()
        assert result["status"] == "accepted" and result["source"] == "PICO_STATE"
        assert port.sent.count("rail calibrate") == 1
        req.update(action="rail_cal_save", request_id=str(uuid.uuid4()))
        result = client.post("/api/hardware-test", json=req).json()
        assert result["status"] == "refused" and result["reason"] == "CAL_SAVE_NO_VALID_MEASUREMENT"
        port.state["auto_rail"]["calibration"][1] = [35, 1.25, 0.10, 1]
        port.inbox.put(json.dumps(port.state))
        wait_for(client, lambda s: (s.get("state") or {}).get("auto_rail", {}).get("calibration", [])[1][3] == 1)
        time.sleep(2.05)  # allow the intentional flash-save rate limit to expire
        req["request_id"] = str(uuid.uuid4())
        result = client.post("/api/hardware-test", json=req).json()
        assert result["status"] == "completed" and result["source"] == "PICO_STATE"
        assert port.sent.count("rail calsave") == 2


class JogPort(BenchPort):
    def __init__(self):
        super().__init__()
        self.state["motion"].update(sonar_raw_cm=9.88, sonar_filtered_cm=9.90)
        self.state["manual_jog"] = {"phase": "IDLE", "result_seq": 0, "reason": "IDLE"}
        self.inbox.put(json.dumps(self.state))

    def write_line(self, line):
        if not line.startswith("jog "):
            return super().write_line(line)
        self.sent.append(line)
        jog = dict(self.state["manual_jog"])
        jog["result_seq"] += 1
        if line in ("jog stop", "jog release"):
            jog.update(phase="STOPPED", reason="BUTTON_RELEASE_OR_STOP", actual_pwm_pct=0)
            motion = dict(self.state["motion"], moving=False, pwm_pct=0)
        else:
            jog.update(phase="MOVING", reason="STARTED_PWM_RAMP_SONAR_FEEDBACK",
                       dir_level=0 if " a " in line else 1,
                       requested_pwm_pct=int(line.rsplit(" ", 1)[1]), actual_pwm_pct=5,
                       start_cm=9.90, end_cm=9.93, delta_cm=0.03)
            motion = dict(self.state["motion"], moving=True, pwm_pct=5,
                          sonar_filtered_cm=9.93)
        self.state = dict(self.state, motion=motion, manual_jog=jog)
        self.inbox.put(json.dumps(self.state))


def test_leased_real_pico_jog_requires_confirmation_and_reports_telemetry():
    port = JogPort()
    with TestClient(create_app(lambda: port, source="pico", access_code="test")) as client:
        assert client.post("/api/jog", json={"action": "start_a", "hold_id": str(uuid.uuid4()),
                                                   "duty": 20, "confirmed": True}).status_code == 401
        client.post("/api/login", json={"code": "test"})
        wait_for(client, lambda s: "manual_jog" in (s.get("state") or {}))
        hold = str(uuid.uuid4())
        request = {"action": "start_a", "hold_id": hold, "duty": 20}
        assert client.post("/api/jog", json=request).json()["reason"] == \
            "CUTOFF_AND_C2_POSITION_CONFIRMATION_REQUIRED"
        assert "jog a 20" not in port.sent
        request["confirmed"] = True
        started = client.post("/api/jog", json=request).json()
        assert started["status"] == "sent" and started["accepted"] is False
        assert "jog a 20" in port.sent
        other_hold = {"action": "start_b", "hold_id": str(uuid.uuid4()),
                      "duty": 40, "confirmed": True}
        assert client.post("/api/jog", json=other_hold).json()["reason"] == "JOG_ALREADY_ACTIVE"
        assert "jog b 40" not in port.sent
        seen = wait_for(client, lambda s: (s.get("state") or {}).get("manual_jog", {}).get("phase") == "MOVING")
        assert seen["state"]["manual_jog"]["requested_pwm_pct"] == 20
        assert seen["state"]["manual_jog"]["delta_cm"] > 0
        stopped = client.post("/api/jog", json={"action": "release", "hold_id": hold}).json()
        assert stopped["status"] == "sent" and "jog release" in port.sent
        assert "jog stop" not in port.sent
        assert client.post("/api/jog", json={"action": "renew", "hold_id": hold}).json()["status"] == "refused"
        assert client.post("/api/jog", json=request).json()["reason"] == "HOLD_CANCELLED_OR_MISSING"
        emergency = client.post("/api/jog", json={"action": "stop", "hold_id": str(uuid.uuid4())}).json()
        assert emergency["status"] == "sent" and "jog stop" in port.sent


def test_jog_is_unavailable_in_simulator():
    with TestClient(create_app(lambda: SimPico(), source="sim", access_code="test")) as client:
        client.post("/api/login", json={"code": "test"})
        response = client.post("/api/jog", json={"action": "start_a",
                               "hold_id": str(uuid.uuid4()), "duty": 20, "confirmed": True})
        assert response.status_code == 409 and response.json()["reason"] == "REAL_PICO_REQUIRED"

def test_auto_rail_web_requires_operator_confirmation_and_reports_real_pico_refusal():
    port = RailPort()
    with TestClient(create_app(lambda: port, source="pico", access_code="test")) as client:
        client.post("/api/login", json={"code": "test"})
        wait_for(client, lambda s: "auto_rail" in (s.get("state") or {}))
        req = {"action": "rail_arm", "request_id": str(uuid.uuid4())}
        assert client.post("/api/hardware-test", json=req).json()["reason"] == \
            "GP18_AND_PHYSICAL_CUTOFF_CONFIRMATION_REQUIRED"
        assert "rail arm" not in port.sent
        req["request_id"] = str(uuid.uuid4())
        req["confirmed_rail"] = True
        result = client.post("/api/hardware-test", json=req).json()
        assert result["status"] == "refused"
        assert result["reason"] == "HOME_WITNESS_REQUIRED"
        assert port.sent.count("rail arm") == 1
        stop = client.post("/api/hardware-test", json={"action": "rail_stop",
                               "request_id": str(uuid.uuid4())}).json()
        assert stop["status"] == "completed" and "rail stop" in port.sent


def test_single_far_home_witness_is_real_pico_correlated_and_does_not_arm_motor():
    port = RailPort()
    with TestClient(create_app(lambda: port, source="pico", access_code="test")) as client:
        client.post("/api/login", json={"code": "test"})
        wait_for(client, lambda s: "auto_rail" in (s.get("state") or {}))
        req = {"action": "rail_reference", "request_id": str(uuid.uuid4())}
        refused = client.post("/api/hardware-test", json=req).json()
        assert refused["status"] == "refused" and "rail reference" not in port.sent
        req["request_id"] = str(uuid.uuid4())
        req["confirmed_rail"] = True
        result = client.post("/api/hardware-test", json=req).json()
        assert result["status"] == "completed" and result["reason"] == "HOME_WITNESSED_SONAR_ONLY"
        assert port.state["auto_rail"]["home_limit_installed"] is False
        assert "rail reference" in port.sent and "rail arm" not in port.sent


def test_manual_home_timed_c2_uses_pico_result_without_fabricating_arrival():
    port = RailPort()
    with TestClient(create_app(lambda: port, source="pico", access_code="test")) as client:
        client.post("/api/login", json={"code": "test"})
        wait_for(client, lambda s: "auto_rail" in (s.get("state") or {}))
        assert post(client, "rail_manual_home").json()["reason"] == \
            "MOTOR_POWER_OFF_AND_PHYSICAL_HOME_CONFIRMATION_REQUIRED"
        home = client.post("/api/hardware-test", json={"action": "rail_manual_home",
                           "request_id": str(uuid.uuid4()), "confirmed_rail": True}).json()
        assert home["status"] == "completed" and "rail manualhome" in port.sent
        assert not port.state["auto_rail"]["home_witnessed"]
        arm = client.post("/api/hardware-test", json={"action": "rail_arm",
                          "request_id": str(uuid.uuid4()), "confirmed_rail": True}).json()
        assert arm["accepted"] and port.state["auto_rail"]["timed_only"]
        move = client.post("/api/hardware-test", json={"action": "rail_c2",
                           "request_id": str(uuid.uuid4()), "confirmed_rail": True}).json()
        assert move["accepted"] and move["status"] == "accepted"
        assert port.sent[-1] == "rail c2" and "rail stop" not in port.sent
        rail = dict(port.state["auto_rail"], phase="TIMED_DONE",
                    reason="TIMED_RUN_COMPLETE_POSITION_UNVERIFIED",
                    result_seq=port.state["auto_rail"]["result_seq"] + 1,
                    manual_home_confirmed=False, manual_ref_valid=False, timed_only=False)
        port.state = dict(port.state, auto_rail=rail)
        port.inbox.put(json.dumps(port.state))
        state = wait_for(client, lambda s: (s.get("last_hardware_test") or {}).get("status") == "completed")
        assert state["last_hardware_test"]["reason"] == "TIMED_RUN_COMPLETE_POSITION_UNVERIFIED"
        assert state["state"]["auto_rail"]["phase"] != "ARRIVED"
        time.sleep(1.01)  # a real timed motor run exceeds the HOME-confirm cooldown
        again = client.post("/api/hardware-test", json={"action": "rail_manual_home",
                            "request_id": str(uuid.uuid4()), "confirmed_rail": True}).json()
        assert again["status"] == "completed" and port.state["auto_rail"]["manual_ref_valid"], again
        assert port.state["auto_rail"]["phase"] == "IDLE"
        second = client.post("/api/hardware-test", json={"action": "rail_c2",
                             "request_id": str(uuid.uuid4()), "confirmed_rail": True}).json()
        assert second["status"] == "accepted" and port.sent[-1] == "rail c2"


def test_equal_time_reverse_requires_home_cutoff_and_pico_completed_c2_record():
    port = RailPort()
    with TestClient(create_app(lambda: port, source="pico", access_code="test")) as client:
        client.post("/api/login", json={"code": "test"})
        wait_for(client, lambda s: "auto_rail" in (s.get("state") or {}))
        assert post(client, "rail_reverse_c2").json()["reason"] == \
            "PHYSICAL_C2_AND_CUTOFF_CONFIRMATION_REQUIRED"
        req = {"action": "rail_reverse_c2", "confirmed_rail": True,
               "request_id": str(uuid.uuid4())}
        assert client.post("/api/hardware-test", json=req).json()["reason"] == \
            "RIGHT_ROUTE_REQUIRES_INDEPENDENT_HOME_END_CUTOFF"
        assert "rail reversec2 confirmed" not in port.sent
        port.state["auto_rail"].update(end_verified=True, reverse_c2_ready=True,
                                       last_home_c2_on_ms=10000,
                                       calibration=[[0, 0, 0, 0]] * 3 + [[35, 0.973, 0.02, 1]])
        port.inbox.put(json.dumps(port.state))
        wait_for(client, lambda s: (s.get("state") or {}).get("auto_rail", {}).get("end_verified"))
        req["request_id"] = str(uuid.uuid4())
        assert client.post("/api/hardware-test", json=req).json()["reason"] == \
            "REVERSE_C2_EQUAL_TIME_EXCEEDS_RIGHT_WATCHDOG"
        port.state["auto_rail"]["last_home_c2_on_ms"] = 7800
        port.inbox.put(json.dumps(port.state))
        wait_for(client, lambda s: (s.get("state") or {}).get("auto_rail", {}).get("last_home_c2_on_ms") == 7800)
        req["request_id"] = str(uuid.uuid4())
        accepted = client.post("/api/hardware-test", json=req).json()
        assert accepted["status"] == "accepted" and port.sent[-1] == "rail reversec2 confirmed"
        assert port.state["auto_rail"]["planned_motor_on_ms"] == 7800


def test_direct_one_click_timed_c1_from_manual_home_requires_safety_confirmation():
    port = RailPort()
    with TestClient(create_app(lambda: port, source="pico", access_code="test")) as client:
        client.post("/api/login", json={"code": "test"})
        wait_for(client, lambda s: "auto_rail" in (s.get("state") or {}))
        home = client.post("/api/hardware-test", json={"action": "rail_manual_home",
                           "request_id": str(uuid.uuid4()), "confirmed_rail": True}).json()
        assert home["accepted"]
        assert post(client, "rail_c1").json()["reason"] == \
            "CLEAR_RAIL_AND_PHYSICAL_12V_CUTOFF_CONFIRMATION_REQUIRED"
        move = client.post("/api/hardware-test", json={"action": "rail_c1",
                           "request_id": str(uuid.uuid4()), "confirmed_rail": True}).json()
        assert move["accepted"] and port.sent[-1] == "rail c1"
        assert "rail arm" not in port.sent and "rail stop" not in port.sent


def test_manual_c1_reference_is_distinct_from_home_and_requires_operator_confirmation():
    port = RailPort()
    with TestClient(create_app(lambda: port, source="pico", access_code="test")) as client:
        client.post("/api/login", json={"code": "test"})
        wait_for(client, lambda s: "auto_rail" in (s.get("state") or {}))
        assert post(client, "rail_manual_c1").json()["reason"] == \
            "MOTOR_POWER_OFF_AND_PHYSICAL_COLUMN_CONFIRMATION_REQUIRED"
        confirmed = client.post("/api/hardware-test", json={"action": "rail_manual_c1",
                                "request_id": str(uuid.uuid4()), "confirmed_rail": True}).json()
        assert confirmed["status"] == "completed"
        assert port.state["auto_rail"]["manual_ref_column"] == 1
        assert not port.state["auto_rail"]["manual_home_confirmed"]
        assert "rail manualc1" in port.sent and "rail c2" not in port.sent


def test_existing_auto_column_buttons_allow_only_supervised_leftward_c1_then_c2():
    port = RailPort()
    with TestClient(create_app(lambda: port, source="pico", access_code="test")) as client:
        client.post("/api/login", json={"code": "test"})
        wait_for(client, lambda s: "auto_rail" in (s.get("state") or {}))
        ref = client.post("/api/hardware-test", json={"action": "rail_reference",
                          "request_id": str(uuid.uuid4()), "confirmed_rail": True}).json()
        assert ref["status"] == "completed"
        arm = client.post("/api/hardware-test", json={"action": "rail_arm",
                          "request_id": str(uuid.uuid4()), "confirmed_rail": True}).json()
        assert arm["status"] == "accepted" and port.state["auto_rail"]["left_only"] is True
        move = post(client, "rail_c1").json()
        assert move["status"] == "accepted" and "rail c1" in port.sent
        rail = dict(port.state["auto_rail"], phase="ARRIVED",
                    reason="ARRIVED_SUPERVISED_LEFT_ONLY_3_ECHOES",
                    result_seq=port.state["auto_rail"]["result_seq"] + 1)
        port.state = dict(port.state, auto_rail=rail)
        port.inbox.put(json.dumps(port.state))
        wait_for(client, lambda s: (s.get("last_hardware_test") or {}).get("status") == "completed")
        move2 = post(client, "rail_c2").json()
        assert move2["status"] == "accepted" and "rail c2" in port.sent
        assert move2["request_id"] != move["request_id"]
        assert port.state["auto_rail"]["move_id"] == 2
        assert "rail c3" not in port.sent and "sub c1" not in port.sent


def test_home_full_and_retreat_use_fixed_pico_commands_and_retreat_needs_confirmation():
    port = RailPort()
    with TestClient(create_app(lambda: port, source="pico", access_code="test")) as client:
        client.post("/api/login", json={"code": "test"})
        wait_for(client, lambda s: "auto_rail" in (s.get("state") or {}))
        for action, line in (("rail_home", "rail home"), ("rail_full", "rail full")):
            result = client.post("/api/hardware-test", json={"action": action,
                                 "request_id": str(uuid.uuid4())}).json()
            assert result["status"] == "refused" and line in port.sent
        denied = client.post("/api/hardware-test", json={"action": "rail_retreat",
                             "request_id": str(uuid.uuid4())}).json()
        assert denied["reason"] == "LEFT_RETREAT_GP18_AND_CUTOFF_CONFIRMATION_REQUIRED"
        assert "rail seek" not in port.sent and "rail retreat" not in port.sent


def test_left_retreat_sends_limit_seek_and_completes_when_pico_reports_gp18_reached():
    port = RailPort()
    with TestClient(create_app(lambda: port, source="pico", access_code="test")) as client:
        client.post("/api/login", json={"code": "test"})
        wait_for(client, lambda s: "auto_rail" in (s.get("state") or {}))
        assert client.post("/api/hardware-test", json={"action": "rail_manual_c2", "confirmed_rail": True,
                           "request_id": str(uuid.uuid4())}).json()["status"] == "completed"
        result = client.post("/api/hardware-test", json={"action": "rail_retreat", "confirmed_rail": True,
                             "request_id": str(uuid.uuid4())}).json()
        assert port.sent.count("rail seek") == 1 and "rail retreat" not in port.sent
        assert result["status"] == "completed" and result["reason"] == "LIMIT_SEEK_GP18_REACHED_RETURN_PENDING"


def test_auto_rail_web_acceptance_then_pico_reported_arrival():
    port = RailPort()
    port.rail_ready = True
    with TestClient(create_app(lambda: port, source="pico", access_code="test")) as client:
        client.post("/api/login", json={"code": "test"})
        wait_for(client, lambda s: "auto_rail" in (s.get("state") or {}))
        arm = client.post("/api/hardware-test", json={"action": "rail_arm",
                          "request_id": str(uuid.uuid4()), "confirmed_rail": True}).json()
        assert arm["status"] == "accepted" and port.sent.count("rail arm") == 1
        move = post(client, "rail_c2").json()
        assert move["status"] == "accepted" and move["reason"] == "STARTED_SONAR_FEEDBACK"
        assert move["request_id"] and move["source"] == "PICO_STATE"
        assert port.sent.count("rail c2") == 1
        assert "rail stop" not in port.sent  # one-click control has no button-release STOP
        assert port.state["auto_rail"]["target_cm"] == 9.9
        rail = dict(port.state["auto_rail"], phase="ARRIVED",
                    reason="ARRIVED_3_FRESH_ECHOES_MOTOR_OFF",
                    result_seq=port.state["auto_rail"]["result_seq"] + 1)
        port.state = dict(port.state, auto_rail=rail)
        port.inbox.put(json.dumps(port.state))
        state = wait_for(client, lambda s: (s.get("last_hardware_test") or {}).get("status") == "completed")
        assert state["last_hardware_test"]["reason"] == "ARRIVED_3_FRESH_ECHOES_MOTOR_OFF"
        assert state["last_hardware_test"]["request_id"] == move["request_id"]
        assert state["state"]["auto_rail"]["move_id"] == 1


def test_auto_subsystem_waits_for_real_drop_closure_and_uses_bench_counts():
    port = RailPort()
    port.rail_ready = True
    with TestClient(create_app(lambda: port, source="pico", access_code="test")) as client:
        client.post("/api/login", json={"code": "test"})
        wait_for(client, lambda s: "auto_rail" in (s.get("state") or {}))
        arm = client.post("/api/hardware-test", json={"action": "sub_arm",
                          "request_id": str(uuid.uuid4()), "confirmed_rail": True}).json()
        assert arm["status"] == "accepted" and "sub arm" in port.sent
        move = post(client, "sub_c2").json()
        assert move["status"] == "accepted" and "sub c2" in port.sent
        rail = dict(port.state["auto_rail"], phase="DROP_WAIT",
                    reason="ARRIVED_MOTOR_OFF_REQUESTING_DROP",
                    result_seq=port.state["auto_rail"]["result_seq"] + 1)
        port.state = dict(port.state, auto_rail=rail)
        port.inbox.put(json.dumps(port.state))
        wait_for(client, lambda s: (s.get("state") or {}).get("auto_rail", {}).get("phase") == "DROP_WAIT")
        assert client.get("/api/state").json()["last_hardware_test"]["status"] != "completed"
        rail.update(phase="ARRIVED", reason="ARRIVED_AND_DROP_CLOSED_BENCH_COUNTED", result_seq=rail["result_seq"] + 1)
        demo = {"active": False, "counts": [3, 1, 0]}
        port.state = dict(port.state, auto_rail=rail, manual_demo=demo)
        port.inbox.put(json.dumps(port.state))
        state = wait_for(client, lambda s: (s.get("last_hardware_test") or {}).get("status") == "completed")
        assert state["state"]["manual_demo"]["counts"] == [3, 1, 0]
        assert state["last_hardware_test"]["reason"] == "ARRIVED_AND_DROP_CLOSED_BENCH_COUNTED"


@pytest.mark.parametrize("letter", ["a", "b"])
def test_unloaded_motor_web_arm_direction_and_stop(letter):
    port = MotorBenchPort()
    with TestClient(create_app(lambda: port, source="pico", access_code="test")) as client:
        client.post("/api/login", json={"code": "test"})
        wait_for(client, lambda s: s["control_ready"])
        assert post(client, "motor_" + letter).json()["reason"] == "MOTOR_BENCH_NOT_ARMED"
        assert post(client, "motor_arm").json()["reason"] == "UNLOADED_CONFIRMATION_REQUIRED"
        assert post(client, "motor_status").json()["reason"] == "STATUS_RECEIVED"
        arm = client.post("/api/hardware-test", json={"action": "motor_arm", "request_id": str(uuid.uuid4()),
                                                      "confirmed_unloaded": True}).json()
        assert arm["accepted"] and arm["reason"] == "ARMED"
        wait_for(client, lambda s: s["state"]["motion"].get("bench_armed") is True)
        result = post(client, "motor_" + letter).json()
        assert result["accepted"] and result["reason"] == "STARTED_" + letter.upper()
        wait_for(client, lambda s: (s["last_hardware_test"] or {}).get("reason") == "PULSE_REPORTED_COMPLETE")
        stopped = post(client, "motor_stop").json()
        assert stopped["accepted"] and stopped["reason"] == "STOPPED"
        assert port.sent.count("motor bench arm unloaded") == 1
        assert port.sent.count("motor bench " + letter) == 1
        assert port.sent.count("motor bench stop") == 1


def test_motor_bench_refuses_fault_or_open_limit_and_never_sends():
    port = MotorBenchPort()
    port.state["motion"]["gp18_high"] = True
    port.inbox.put(json.dumps(port.state))
    with TestClient(create_app(lambda: port, source="pico", access_code="test")) as client:
        client.post("/api/login", json={"code": "test"})
        wait_for(client, lambda s: s["control_ready"] and s["state"]["motion"]["gp18_high"])
        result = client.post("/api/hardware-test", json={"action": "motor_arm", "request_id": str(uuid.uuid4()),
                                                      "confirmed_unloaded": True}).json()
        assert result["reason"] == "MOTOR_BENCH_INTERLOCK"
        assert "motor bench arm unloaded" not in port.sent


def test_motor_bench_strength_escalation_requires_completed_lower_pulse_and_confirmation():
    port = MotorBenchPort()
    with TestClient(create_app(lambda: port, source="pico", access_code="test")) as client:
        client.post("/api/login", json={"code": "test"})
        wait_for(client, lambda s: s["control_ready"])
        def req(level, no_move):
            return client.post("/api/hardware-test", json={"action": "motor_arm", "request_id": str(uuid.uuid4()),
                                                           "strength": level, "confirmed_unloaded": True,
                                                           "confirmed_no_movement": no_move}).json()
        assert req(2, False)["reason"] == "PREVIOUS_NO_MOVEMENT_CONFIRMATION_REQUIRED"
        assert req(2, True)["reason"] == "LOWER_LEVEL_NOT_COMPLETED"
        assert req(1, False)["reason"] == "ARMED"
        wait_for(client, lambda s: s["state"]["motion"].get("bench_armed") is True)
        assert post(client, "motor_a").json()["reason"] == "STARTED_A"
        wait_for(client, lambda s: s["state"]["motion"].get("bench_completed_level") == 1)
        time.sleep(1.05)  # existing arm rate limit
        assert req(2, True)["reason"] == "ARMED"
        wait_for(client, lambda s: s["state"]["motion"].get("bench_level") == 2)
        result = client.post("/api/hardware-test", json={"action": "motor_b", "strength": 2,
                                                      "request_id": str(uuid.uuid4())}).json()
        assert result["reason"] == "STARTED_B" and result["requested_duty_pct"] == 20
        assert result["requested_duration_ms"] == 250
        wait_for(client, lambda s: s["state"]["motion"].get("bench_completed_level") == 2)
        time.sleep(1.05)
        assert req(3, True)["reason"] == "ARMED"
        assert "motor bench arm unloaded 2" in port.sent
        assert "motor bench arm unloaded 3" in port.sent


def test_queued_only_never_counts_as_motor_acceptance():
    class QueuedOnlyPort(MotorBenchPort):
        def write_line(self, line):
            if line == "motor bench arm unloaded":
                self.sent.append(line)
                self.inbox.put("[MOTOR-BENCH] QUEUED; await motor-task acceptance/refusal")
            else:
                super().write_line(line)
    port = QueuedOnlyPort()
    with TestClient(create_app(lambda: port, source="pico", access_code="test")) as client:
        client.post("/api/login", json={"code": "test"})
        wait_for(client, lambda s: s["control_ready"])
        result = client.post("/api/hardware-test", json={"action": "motor_arm", "request_id": str(uuid.uuid4()),
                                                      "confirmed_unloaded": True}).json()
        assert result["accepted"] is False and result["reason"] == "MOTOR_TASK_NO_RESULT"
        assert "motor bench a" not in port.sent and "motor bench b" not in port.sent


def test_old_firmware_is_refused_before_motor_command():
    port = MotorBenchPort()
    port.inbox = queue.Queue()
    port.inbox.put('{"type":"hello","proto":1,"board":"pico_w","boot_id":71,"fw":"team71-ms3-rtos"}')
    port.inbox.put(json.dumps(port.state))
    with TestClient(create_app(lambda: port, source="pico", access_code="test")) as client:
        client.post("/api/login", json={"code": "test"})
        wait_for(client, lambda s: s["control_ready"])
        result = post(client, "motor_status").json()
        assert result["reason"] == "FIRMWARE_UPDATE_REQUIRED"
        assert "motor bench status" not in port.sent


class ManualDemoPort(BenchPort):
    def __init__(self):
        super().__init__()
        self.state["manual_demo"] = {"active": False, "selected_column": 0, "aligned": False,
                                     "drop_running": False, "counts": [0, 0, 0], "seq": 0}
        self.state["manual_demo_detail"] = {"witness": "WAITING_FOR_POSITION", "drop_phase": "IDLE",
                                            "target_cm": None, "error_cm": None}
        self.inbox.put(json.dumps(self.state))

    def write_line(self, line):
        if not line.startswith("demo "):
            return super().write_line(line)
        self.sent.append(line)
        ids = {"demo on": 108, "demo off": 109, "demo column 1": 110, "demo column 2": 110,
               "demo column 3": 110, "demo drop": 111, "demo status": 112}
        d = dict(self.state["manual_demo"])
        if line == "demo on":
            d.update(active=True, selected_column=0, aligned=False)
        elif line == "demo off":
            d.update(active=False, aligned=False)
        elif line.startswith("demo column"):
            d.update(selected_column=int(line[-1]), aligned=False)
        elif line == "demo drop":
            d.update(drop_running=True, aligned=False)
        d["seq"] += 1
        self.state = dict(self.state, manual_demo=d)
        self.inbox.put(json.dumps(self.state))
        self.inbox.put(f"[DEMO] seq={d['seq']} cmd={ids[line]} ACCEPTED reason=TEST col={d['selected_column']} "
                       "aligned=0 stable=0 running=0 bench_counts=[0,0,0]; MANUAL SONAR ONLY")


def test_real_manual_demo_commands_are_distinct_and_count_is_pico_authoritative():
    port = ManualDemoPort()
    with TestClient(create_app(lambda: port, source="pico", access_code="test")) as client:
        client.post("/api/login", json={"code": "test"})
        wait_for(client, lambda s: s["control_ready"] and "manual_demo" in (s["state"] or {}))
        assert post(client, "demo_on").json()["reason"] == "MOTOR_POWER_OFF_AND_GATE_CLOSED_CONFIRMATION_REQUIRED"
        on = client.post("/api/hardware-test", json={"action": "demo_on", "request_id": str(uuid.uuid4()),
                                                      "confirmed_manual": True}).json()
        assert on["accepted"] and on["status"] == "accepted"
        c1 = post(client, "demo_select_1").json()
        assert c1["accepted"] and port.sent.count("demo column 1") == 1
        assert post(client, "demo_drop").json()["reason"] == "NOT_STABLY_ALIGNED"
        select = post(client, "demo_select_2").json()
        assert select["accepted"] and port.sent.count("demo column 2") == 1
        assert post(client, "demo_drop").json()["reason"] == "NOT_STABLY_ALIGNED"
        assert "demo drop" not in port.sent
        d = dict(port.state["manual_demo"], aligned=True)
        port.state = dict(port.state, manual_demo=d)
        port.inbox.put(json.dumps(port.state))
        wait_for(client, lambda s: (s["state"] or {}).get("manual_demo", {}).get("aligned") is True)
        started = post(client, "demo_drop").json()
        assert started["accepted"] and started["status"] == "accepted"
        assert (client.get("/api/state").json()["state"]["manual_demo"]["counts"]) == [0, 0, 0]
        d = dict(port.state["manual_demo"], drop_running=False, counts=[0, 1, 0],
                 last_reason="GATE_CLOSED_BENCH_COUNTED")
        port.state = dict(port.state, manual_demo=d)
        port.inbox.put(json.dumps(port.state))
        wait_for(client, lambda s: (s["state"] or {}).get("manual_demo", {}).get("counts") == [0, 1, 0])
        assert post(client, "demo_select_3").json()["accepted"]
        assert "motor bench a" not in port.sent and "motor bench b" not in port.sent


def test_real_manual_c1_drop_counts_only_from_pico_completion():
    port = ManualDemoPort()
    with TestClient(create_app(lambda: port, source="pico", access_code="test")) as client:
        client.post("/api/login", json={"code": "test"})
        wait_for(client, lambda s: s["control_ready"] and "manual_demo" in (s["state"] or {}))
        assert client.post("/api/hardware-test", json={"action": "demo_on",
                           "request_id": str(uuid.uuid4()), "confirmed_manual": True}).json()["accepted"]
        assert post(client, "demo_select_1").json()["accepted"]
        assert post(client, "demo_drop").json()["reason"] == "NOT_STABLY_ALIGNED"
        d = dict(port.state["manual_demo"], aligned=True, stable=3)
        port.state = dict(port.state, manual_demo=d,
                          manual_demo_detail={"witness": "DROP_READY", "drop_phase": "IDLE",
                                              "target_cm": 2.90, "error_cm": 0.02})
        port.inbox.put(json.dumps(port.state))
        wait_for(client, lambda s: (s["state"] or {}).get("manual_demo", {}).get("aligned") is True)
        assert post(client, "demo_drop").json()["accepted"]
        assert client.get("/api/state").json()["state"]["manual_demo"]["counts"] == [0, 0, 0]
        d = dict(port.state["manual_demo"], drop_running=False, counts=[1, 0, 0])
        port.state = dict(port.state, manual_demo=d)
        port.inbox.put(json.dumps(port.state))
        wait_for(client, lambda s: (s["state"] or {}).get("manual_demo", {}).get("counts") == [1, 0, 0])
        assert "motor bench a" not in port.sent


@pytest.mark.parametrize("gp18_high, expected", [(False, "accepted"), (True, "refused")])
def test_manual_c3_16_26_web_drop_respects_real_limit(gp18_high, expected):
    port = ManualDemoPort()
    port.state["manual_demo"].update(active=True, selected_column=3, aligned=True, stable=3,
                                      counts=[3, 3, 0])
    port.state["manual_demo_detail"].update(witness="DROP_READY", target_cm=16.20,
                                             band_min_cm=16.00, band_max_cm=16.30, error_cm=-0.06)
    port.state["motion"].update(sonar_raw_cm=16.26, sonar_filtered_cm=16.26,
                                gp18_high=gp18_high, fault=gp18_high)
    port.inbox.put(json.dumps(port.state))
    with TestClient(create_app(lambda: port, source="pico", access_code="test")) as client:
        client.post("/api/login", json={"code": "test"})
        wait_for(client, lambda s: s["control_ready"] and
                 (s["state"] or {}).get("manual_demo", {}).get("selected_column") == 3)
        result = post(client, "demo_drop").json()
        assert result["status"] == expected
        assert ("demo drop" in port.sent) is (not gp18_high)


class ResetTestPort(BenchPort):
    def __init__(self, verified=False):
        super().__init__()
        self.state["reset_test"] = {"ready": True, "verified": verified, "phase": "IDLE",
                                    "pwm_active": False, "pulse_us": 0,
                                    "closed_us": 1150, "requested_open_us": 600, "hold_ms": 5000, "seq": 0}
        self.inbox.put(json.dumps(self.state))

    def report(self, cmd, status, phase, reason):
        d = dict(self.state["reset_test"])
        d["seq"] += 1
        d["phase"] = phase
        self.state = dict(self.state, reset_test=d)
        self.inbox.put(json.dumps(self.state))
        self.inbox.put(f"[RESET-TEST] seq={d['seq']} cmd={cmd} {status} phase={phase} "
                       f"reason={reason} GP14_PWM={'ACTIVE' if d['pwm_active'] else 'OFF'} "
                       f"pulse={d['pulse_us']}us ready={int(d['ready'])} verified={int(d['verified'])}")

    def advance(self, phase, pulse):
        self.state["reset_test"].update(phase=phase, pulse_us=pulse,
                                        ready=phase == "COMPLETED")
        self.report(113, "ACCEPTED", phase, phase)

    def write_line(self, line):
        if line not in ("rservo demo start", "rservo demo stop"):
            return super().write_line(line)
        self.sent.append(line)
        d = dict(self.state["reset_test"])
        if line == "rservo demo start":
            d.update(ready=False, pwm_active=True, pulse_us=1150)
            status, reason, phase, cmd = "ACCEPTED", "STARTED_AT_CLOSED_1150", "STARTED", 113
        else:
            status, reason, phase, cmd = "ACCEPTED", "ABORTED_PWM_OFF", "ABORTED", 114
            d.update(pwm_active=False, pulse_us=0, ready=False)
        self.state = dict(self.state, reset_test=d)
        self.report(cmd, status, phase, reason)


def test_reset_600_supervised_start_with_unverified_return_and_manual_demo_counts():
    port = ResetTestPort(verified=False)
    port.state["manual_demo"] = {"active": True, "drop_running": False,
                                  "counts": [3, 3, 3], "selected_column": 3}
    port.inbox.put(json.dumps(port.state))
    with TestClient(create_app(lambda: port, source="pico", access_code="test")) as client:
        client.post("/api/login", json={"code": "test"})
        wait_for(client, lambda s: s["control_ready"] and (s["state"] or {}).get("manual_demo", {}).get("counts") == [3, 3, 3])
        assert post(client, "reset_test").json()["reason"] == "PHYSICAL_RESET_VERIFICATION_CONFIRMATION_REQUIRED"
        result = client.post("/api/hardware-test", json={"action": "reset_test",
                            "request_id": str(uuid.uuid4()), "confirmed_reset": True}).json()
        assert result["accepted"] and result["status"] == "accepted"
        assert result["reason"] == "STARTED_AT_CLOSED_1150"
        assert client.post("/api/hardware-test", json={"action": "reset_test",
                           "request_id": str(uuid.uuid4()), "confirmed_reset": True}).json()["reason"] == "BUSY"
        for phase, pulse in (("OPENING", 1100), ("OPEN", 600), ("HOLDING", 600),
                             ("CLOSING", 650)):
            port.advance(phase, pulse)
        port.advance("COMPLETED", 1150)
        state = wait_for(client, lambda s: (s["last_hardware_test"] or {}).get("status") == "completed")
        assert state["last_hardware_test"]["reason"] == "COMPLETED"
        assert state["state"]["manual_demo"]["counts"] == [3, 3, 3]
        assert state["state"]["reset_test"]["pulse_us"] == 1150
        assert port.sent.count("rservo demo start") == 1
        assert not any(line.startswith("motor bench") for line in port.sent)


def test_reset_test_requires_live_pico_ack_and_can_be_stopped():
    port = ResetTestPort(verified=False)
    with TestClient(create_app(lambda: port, source="pico", access_code="test")) as client:
        client.post("/api/login", json={"code": "test"})
        wait_for(client, lambda s: s["control_ready"] and (s["state"] or {}).get("reset_test", {}).get("ready"))
        started = client.post("/api/hardware-test", json={"action": "reset_test",
                              "request_id": str(uuid.uuid4()), "confirmed_reset": True}).json()
        assert started["accepted"] and started["status"] == "accepted"
        assert started["reason"] == "STARTED_AT_CLOSED_1150"
        stopped = post(client, "reset_stop").json()
        assert stopped["accepted"] and stopped["reason"] == "ABORTED_PWM_OFF", stopped
        state = wait_for(client, lambda s: (s["state"] or {}).get("reset_test", {}).get("phase") == "ABORTED")
        assert state["state"]["reset_test"]["pwm_active"] is False
        assert port.sent.count("rservo demo start") == 1 and port.sent.count("rservo demo stop") == 1


class ResetCalPort(ResetTestPort):
    def __init__(self):
        super().__init__(verified=False)
        self.state["reset_test"].update(calibration_active=False, calibration_seq=0)
        self.inbox.put(json.dumps(self.state))

    def write_line(self, line):
        if line not in ("rservo cal start 1150", "rservo step -50", "rservo step +50"):
            return super().write_line(line)
        self.sent.append(line)
        d = dict(self.state["reset_test"])
        if line == "rservo cal start 1150":
            d.update(calibration_active=True, pwm_active=True, pulse_us=1150)
            cmd = 101
        else:
            d["pulse_us"] += -50 if line.endswith("-50") else 50
            cmd = 102
        d["calibration_seq"] += 1
        self.state = dict(self.state, reset_test=d)
        self.inbox.put(json.dumps(self.state))
        self.inbox.put(f"[RSERVO] calibration seq={d['calibration_seq']} cmd={cmd} OK, "
                       f"pulse now={d['pulse_us']}us; gate UNARMED")


def test_manual_reset_web_calibration_uses_fixed_steps_and_pico_replies():
    port = ResetCalPort()
    with TestClient(create_app(lambda: port, source="pico", access_code="test")) as client:
        client.post("/api/login", json={"code": "test"})
        wait_for(client, lambda s: s["control_ready"] and
                 "calibration_seq" in (s["state"] or {}).get("reset_test", {}))
        assert post(client, "reset_cal_start").json()["reason"] == "ATTACHED_SERVO_CUTOFF_CONFIRMATION_REQUIRED"
        start = client.post("/api/hardware-test", json={"action": "reset_cal_start",
                            "request_id": str(uuid.uuid4()), "confirmed_reset": True}).json()
        assert start["accepted"] and start["status"] == "accepted"
        assert post(client, "reset_step_down").json()["accepted"]
        assert wait_for(client, lambda s: (s["state"] or {}).get("reset_test", {}).get("pulse_us") == 1100)
        assert post(client, "reset_step_up").json()["accepted"]
        time.sleep(0.6)
        assert post(client, "reset_step_up").json()["reason"] == "RESET_PULSE_BOUND"
        assert port.sent.count("rservo step -50") == 1 and port.sent.count("rservo step +50") == 1
        assert "rservo demo start" not in port.sent
