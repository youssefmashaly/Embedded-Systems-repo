#!/usr/bin/env python3
"""
ownership_audit.py - static checks for the Team 71 MS3 RTOS firmware (prompt sections 8.2 and 11).
Exit code 0 = all rules pass, 1 = at least one violation (each one is printed with file:line).

This is a grep-level audit run on the source text with comments and string literals removed. It catches
the usual mistakes; it is NOT a proof. Rules:
  R1 Each output pin macro may be WRITTEN (gpio_put / gpio_set_* / pwm_set_* / gpio_init / gpio_set_function)
     only in its owner HAL file.
  R2 Each HAL write function may be called only from its owner task (plus main.c init and safe_halt.c);
     flash record writes/erases (hal_store_write/erase) only from the MotorSafetyMotion task.
  R3 No raw GPIO number in gpio_* / pwm_* calls outside config/pins.h.
  R4 No printf/puts/putchar/stdio in src/tasks or src/hal except task_diag.c and safe_halt.c.
  R5 No sleep_ms/sleep_us/busy_wait* in src/tasks or src/hal (one justified exception: the pre-scheduler
     halt loop in safe_halt.c).
  R6 No portMAX_DELAY anywhere in src/; no vTaskDelay( (non-Until) in Motor/Sonar.
  R7 GP19 (PIN_BUZZER) is referenced in hal_io.c only inside `#if TEAM71_BUZZER_ENABLED`.
  R8 src/logic/ includes no pico/, hardware/ or FreeRTOS headers (host-testable).
  R9 GP23/24/25/29 (CYW43) are never named by our code.
  R10 No credentials in source control: config/wifi_secrets.h must be gitignored and untracked, and no
     git-tracked text file may contain a likely Wi-Fi credential (a non-placeholder TEAM71_WIFI_SSID /
     TEAM71_WIFI_PASSWORD value, a quoted password/psk assignment, or a "wifi set pass <literal>" line).
     Test fixtures use the FAKE_ prefix; documentation uses <placeholders>.
  R11 MG996R build: in the servo driver (hal_motor_servo_cr.c) GP17 (PIN_MOTOR_DIR) is only ever made an
     INPUT with a pull-down (gpio_init / gpio_set_dir(..., GPIO_IN) / gpio_pull_down): never gpio_put,
     never an output, never muxed to PWM (it shares slice 0 with the 50 Hz servo signal). Each motor
     driver file is compiled only under its own TEAM71_MOTOR_DRIVER guard.
"""
import os
import re
import sys

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
SRC = os.path.join(ROOT, "src")

# R1: pin macro -> the only file allowed to write it. GP16/GP17: one motor driver file per build
# (TEAM71_MOTOR_DRIVER, R11); both are called only by the MotorSafetyMotion task (R2).
MOTOR_HAL = ("src/hal/hal_motor_limits.c", "src/hal/hal_motor_servo_cr.c")
SERVO_HAL = "src/hal/hal_motor_servo_cr.c"
PIN_OWNER = {
    "PIN_MOTOR_PWM": MOTOR_HAL,
    "PIN_MOTOR_DIR": MOTOR_HAL,
    "PIN_SERVO_RESET": "src/hal/hal_io.c",
    "PIN_SERVO_DROP": "src/hal/hal_io.c",
    "PIN_BUZZER": "src/hal/hal_io.c",
    "PIN_US_TRIG": "src/hal/hal_echo.c",
    # inputs are configured (gpio_init/pull) only by their HAL file too
    "PIN_LIMIT_LEFT": "src/hal/hal_motor_limits.c",
    "PIN_LIMIT_RIGHT": "src/hal/hal_motor_limits.c",
    "PIN_US_ECHO": "src/hal/hal_echo.c",
    "PIN_BTN_COL1": "src/hal/hal_io.c", "PIN_BTN_COL2": "src/hal/hal_io.c", "PIN_BTN_COL3": "src/hal/hal_io.c",
    "PIN_BTN_DROP": "src/hal/hal_io.c", "PIN_BTN_CONFIRM": "src/hal/hal_io.c", "PIN_BTN_START_OVER": "src/hal/hal_io.c",
}
WRITE_CALL = re.compile(r"\b(gpio_put|gpio_set_\w+|gpio_init|gpio_pull_\w+|gpio_disable_pulls|pwm_set_\w+|"
                        r"pwm_gpio_to_slice_num|pwm_gpio_to_channel|pwm_init)\s*\(([^;]*)")

# R2: HAL write function -> files allowed to call it (main.c = init before the scheduler)
STAGE_A = "src/stage_a_main.c"   # the non-RTOS Stage A super-loop owns everything by design
HAL_OWNER = {
    "hal_motor_drive_level": {"src/tasks/task_motor.c", STAGE_A},
    "hal_motor_set_servo_trim": {"src/tasks/task_motor.c"},
    # flash record writes freeze the CPU: only the motor task, and only with the motor off
    "hal_store_write": {"src/tasks/task_motor.c"},
    "hal_store_erase": {"src/tasks/task_motor.c"},
    "flash_range_erase": {"src/hal/hal_flash_store.c"},
    "flash_range_program": {"src/hal/hal_flash_store.c"},
    "flash_safe_execute": {"src/hal/hal_flash_store.c"},
    "hal_motor_off": {"src/tasks/task_motor.c", "src/tasks/safe_halt.c", "src/main.c", STAGE_A},
    "hal_motor_init": {"src/main.c", "src/rtos_smoke_main.c", STAGE_A},
    "hal_servo_set_us": {"src/tasks/task_actuators.c", STAGE_A},
    "hal_servo_init": {"src/main.c", STAGE_A},
    "hal_buzzer_tone": {"src/tasks/task_actuators.c", STAGE_A},
    "hal_buzzer_init": {"src/main.c", STAGE_A},
    "hal_echo_arm_and_trigger": {"src/tasks/task_sonar.c", STAGE_A},
    "hal_echo_disarm": {"src/tasks/task_sonar.c", STAGE_A},
    "hal_echo_init": {"src/tasks/task_sonar.c", STAGE_A},
    "hal_limits_init": {"src/main.c", "src/rtos_smoke_main.c", STAGE_A},
    "hal_buttons_init": {"src/main.c", STAGE_A},
}
PRINT_OK = {"src/tasks/task_diag.c", "src/tasks/safe_halt.c"}
# Justified R5 exception: safe_halt.c sleeps only in the halt loop that runs when the scheduler NEVER started
# (task/queue creation failed): no task exists, the motor is already off, it just re-prints the halt reason.
SLEEP_OK = {"src/tasks/safe_halt.c"}

def strip(text):
    """Remove comments and string/char literals, keep line structure."""
    out, i, n = [], 0, len(text)
    while i < n:
        c = text[i]
        if text.startswith("//", i):
            j = text.find("\n", i)
            i = n if j < 0 else j
        elif text.startswith("/*", i):
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append("\n" * text.count("\n", i, j))
            i = j
        elif c in "\"'":
            j = i + 1
            while j < n and text[j] != c:
                j += 2 if text[j] == "\\" else 1
            out.append(c + c)
            i = j + 1
        else:
            out.append(c)
            i += 1
    return "".join(out)

def files(under, exts=(".c", ".h")):
    for d, _, fs in os.walk(under):
        for f in sorted(fs):
            if f.endswith(exts):
                p = os.path.join(d, f)
                yield os.path.relpath(p, ROOT).replace("\\", "/"), p

violations = []
def bad(rule, rel, line, msg):
    violations.append(f"{rule} {rel}:{line}: {msg}")

checked = 0
for rel, path in files(SRC):
    raw = open(path, encoding="utf-8", errors="replace").read()
    code = strip(raw)
    lines = code.split("\n")
    checked += 1
    in_tasks_or_hal = rel.startswith("src/tasks/") or rel.startswith("src/hal/")
    for ln, line in enumerate(lines, 1):
        # R1 + R3
        for m in WRITE_CALL.finditer(line):
            args = m.group(2)
            for pin, owner in PIN_OWNER.items():
                owners = owner if isinstance(owner, tuple) else (owner,)
                if re.search(r"\b" + pin + r"\b", args) and rel not in owners:
                    bad("R1", rel, ln, f"{m.group(1)}() on {pin} outside its owner(s) {list(owners)}")
            # R11: GP17 in the servo driver = pulled-down input only
            if rel == SERVO_HAL and re.search(r"\bPIN_MOTOR_DIR\b", args):
                fn = m.group(1)
                ok = fn in ("gpio_init", "gpio_pull_down") or (fn == "gpio_set_dir" and "GPIO_IN" in args)
                if not ok:
                    bad("R11", rel, ln, f"{fn}() on GP17 in the servo driver: GP17 must stay a pulled-down input")
            first = args.split(",")[0].strip().rstrip(")")
            if re.fullmatch(r"\d+u?", first):
                bad("R3", rel, ln, f"raw GPIO number {first} in {m.group(1)}()")
        # R2
        for fn, allowed in HAL_OWNER.items():
            if re.search(r"\b" + fn + r"\s*\(", line) and not rel.startswith("src/hal/") and rel not in allowed:
                bad("R2", rel, ln, f"{fn}() called outside its owner(s) {sorted(allowed)}")
        # R4
        if in_tasks_or_hal and rel not in PRINT_OK and re.search(r"\b(printf|puts|putchar|stdio_\w+|getchar\w*)\s*\(", line):
            bad("R4", rel, ln, "console I/O outside Diagnostics")
        # R5
        if in_tasks_or_hal and rel not in SLEEP_OK and re.search(r"\b(sleep_ms|sleep_us|busy_wait\w*)\s*\(", line):
            bad("R5", rel, ln, "busy-wait/sleep in a task or HAL file")
        # R6
        if "portMAX_DELAY" in line:
            bad("R6", rel, ln, "portMAX_DELAY (unbounded wait)")
        if rel in ("src/tasks/task_motor.c", "src/tasks/task_sonar.c") and re.search(r"\bvTaskDelay\s*\(", line):
            bad("R6", rel, ln, "vTaskDelay in a safety task (use vTaskDelayUntil / bounded notify wait)")
        # R8
        if rel.startswith("src/logic/") and re.search(r'#\s*include\s*[<"](pico/|hardware/|FreeRTOS|task\.h|queue\.h)', raw.split("\n")[ln - 1]):
            bad("R8", rel, ln, "platform header in pure logic")
        # R9
        if re.search(r"\b(GP?(23|24|25|29))\b", line) and rel != "config/pins.h":
            bad("R9", rel, ln, "CYW43-reserved GPIO named")

    # R11: each motor driver file compiled only under its own TEAM71_MOTOR_DRIVER guard
    if rel == SERVO_HAL and not re.search(r"#\s*if\s+TEAM71_MOTOR_DRIVER\s*==\s*MOTOR_DRV_SERVO_CR", raw):
        bad("R11", rel, 1, "servo driver not guarded by #if TEAM71_MOTOR_DRIVER == MOTOR_DRV_SERVO_CR")
    if rel == "src/hal/hal_motor_limits.c" and not re.search(r"#\s*if\s+TEAM71_MOTOR_DRIVER\s*==\s*MOTOR_DRV_MD10C", raw):
        bad("R11", rel, 1, "MD10C motor code not guarded by #if TEAM71_MOTOR_DRIVER == MOTOR_DRV_MD10C")
    # R7: PIN_BUZZER inside #if TEAM71_BUZZER_ENABLED only
    if rel == "src/hal/hal_io.c":
        depth_gate = []   # stack of booleans: is this #if level the buzzer gate?
        for ln, line in enumerate(raw.split("\n"), 1):
            s = line.strip()
            if re.match(r"#\s*if", s):
                depth_gate.append("TEAM71_BUZZER_ENABLED" in s and "!" not in s)
            elif re.match(r"#\s*else|#\s*elif", s) and depth_gate:
                depth_gate[-1] = False
            elif re.match(r"#\s*endif", s) and depth_gate:
                depth_gate.pop()
            elif "PIN_BUZZER" in strip(line) and not any(depth_gate):
                bad("R7", rel, ln, "PIN_BUZZER used outside #if TEAM71_BUZZER_ENABLED")

# ---------------- R10: credentials ----------------
import subprocess
PLACEHOLDER = re.compile(r'^(|your[-_].*|<.*>|FAKE_.*|x+|\*+|\.\.\.|%s|\$\{?\w+\}?|changeme)$', re.I)
CRED_RULES = [
    (re.compile(r'TEAM71_WIFI_(?:SSID|PASSWORD)\s+"([^"]*)"'), "TEAM71_WIFI_* value"),
    (re.compile(r'(?i)\b(?:wifi_?)?(?:password|passwd|passphrase|psk|wpa_?pass)\b\s*[:=]\s*["\']([^"\'\n]{8,})["\']'), "password assignment"),
    (re.compile(r'(?i)\bwifi\s+set\s+pass(?:word)?\s+([^\s`"|]{8,})'), "wifi set pass literal"),
]
cred_files = 0
try:
    top = subprocess.run(["git", "rev-parse", "--show-toplevel"], cwd=ROOT, capture_output=True, text=True,
                         check=True).stdout.strip()
    tracked = subprocess.run(["git", "ls-files", "-z"], cwd=top, capture_output=True, text=True,
                             check=True).stdout.split("\0")
    for t in tracked:
        if not t or t.endswith("tools/ownership_audit.py"):   # its own patterns would match themselves
            continue
        if t.endswith("wifi_secrets.h"):
            bad("R10", t, 0, "wifi_secrets.h is TRACKED by git: remove it (git rm --cached) and rotate the password")
        fp = os.path.join(top, t)
        try:
            if os.path.getsize(fp) > 2_000_000:
                continue
            data = open(fp, "rb").read()
        except OSError:
            continue
        if b"\0" in data[:4096]:
            continue                       # binary
        cred_files += 1
        text = data.decode("utf-8", errors="replace")
        for ln, line in enumerate(text.split("\n"), 1):
            for rx, what in CRED_RULES:
                for m in rx.finditer(line):
                    val = m.group(1).strip().rstrip(";,)")
                    if not PLACEHOLDER.match(val):
                        bad("R10", t, ln, f"likely credential ({what}); use a placeholder or FAKE_ fixture")
    ign = subprocess.run(["git", "check-ignore", "-q", "config/wifi_secrets.h"], cwd=ROOT)
    if ign.returncode != 0:
        bad("R10", ".gitignore", 0, "config/wifi_secrets.h is NOT gitignored")
except (OSError, subprocess.CalledProcessError) as e:
    bad("R10", "-", 0, f"could not run git to check tracked files: {e}")

print(f"ownership_audit: {checked} files checked under src/, {cred_files} tracked text files scanned for credentials")
if violations:
    for v in violations:
        print("VIOLATION", v)
    print(f"ownership_audit: FAILED ({len(violations)} violation(s))")
    sys.exit(1)
print("ownership_audit: PASSED (R1-R11)")
