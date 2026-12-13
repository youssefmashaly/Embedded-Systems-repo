"""Hardware test buttons use fixed real-Pico commands and genuine serial replies."""

import json
import queue
import time
import uuid
import pytest

from fastapi.testclient import TestClient

from backend.app import create_app
from backend.sim_pico import SimPico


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
