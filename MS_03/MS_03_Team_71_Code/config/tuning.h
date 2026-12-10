/*
 * tuning.h - EVERY tunable number in one place (no GPIO numbers: those are in pins.h,
 * no task priorities/stacks: those are in rtos_config.h).
 *
 * STATUS OF EVERY VALUE: starting point, NOT VERIFIED on the assembled machine,
 * unless the comment names a bench measurement. Pure C, also used by host tests.
 */
#ifndef TUNING_H
#define TUNING_H

/* ======================= Buttons ======================= */
#define BUTTON_DEBOUNCE_MS        50u    /* raw level must be stable this long (MS2, bench-tested) */

/* ======================= Servos (SG90, slice 7, 50 Hz) ======================= */
#define SERVO_PWM_PERIOD_US    20000u    /* 50 Hz */
#define DROP_SERVO_CLOSED_US    1100u    /* MS2 bench: drop servo moved OK (user report 2026-11-19) */
#define DROP_SERVO_OPEN_US      1900u
#define DROP_SERVO_TRAVEL_MS     700u    /* ESTIMATE; no position feedback exists */
#define DROP_HOLD_MS            5000u    /* project brief */
#define RESET_SERVO_CLOSED_US   1100u    /* UNVERIFIED (reset servo never bench-tested loaded) */
#define RESET_SERVO_OPEN_US     1900u
#define RESET_SERVO_TRAVEL_MS    700u    /* ESTIMATE */
#define RESET_HOLD_MS           3000u    /* UNVERIFIED */
#define SERVO_MOVE_TIMEOUT_MS   2000u    /* gate "reached" must be reported within this, else FAULT */
/* MG996R RESET servo on GP14 (replaces the reset SG90; the drop SG90 on GP15 is unchanged). Variant (positional or
 * continuous rotation) UNKNOWN, no datasheet: every figure below is ASSUMED or POLICY. RESET_SERVO_CLOSED/OPEN_US
 * above stay the compile-time defaults; `rservo closed|open <us>` trims them in RAM only (lost at reboot, never
 * written to flash) and prints the #define lines to paste here once measured (docs/RESET_SERVO_MG996R.md). */
#define RESET_SERVO_MIN_SAFE_US 1000u    /* ASSUMED: usual hobby-servo command range; trims outside are refused */
#define RESET_SERVO_MAX_SAFE_US 2000u    /* ASSUMED */
#define RSERVO_TEST_HOLD_MS     1000u    /* POLICY: `rservo test` holds OPEN this long, then closes */
_Static_assert(RESET_SERVO_MIN_SAFE_US <= RESET_SERVO_CLOSED_US && RESET_SERVO_CLOSED_US <= RESET_SERVO_MAX_SAFE_US &&
               RESET_SERVO_MIN_SAFE_US <= RESET_SERVO_OPEN_US && RESET_SERVO_OPEN_US <= RESET_SERVO_MAX_SAFE_US,
               "reset servo defaults inside the safe window");

/* ======================= Calibration (ultrasonic -> carriage position) =======================
 * Logical position x (cm) = US_DISTANCE_SIGN * (raw_cm - US_HOME_RAW_CM).
 * x = 0 is "home". x grows toward the RIGHT end if X_GROWS_TO_RIGHT = 1.
 * ALL VALUES BELOW ARE PLACEHOLDERS. Until the team measures them and sets
 * TEAM71_CALIBRATION_MEASURED to 1, the motor task stays in CALIBRATION_REQUIRED
 * and refuses every move (no blind driving toward an unknown end). */
#ifndef TEAM71_CALIBRATION_MEASURED
#define TEAM71_CALIBRATION_MEASURED 0
#endif
#define US_HOME_RAW_CM          8.0f     /* PLACEHOLDER: raw HC-SR04 reading at home */
#define US_DISTANCE_SIGN        1.0f     /* PLACEHOLDER: +1 or -1 */
#define X_GROWS_TO_RIGHT        1        /* PLACEHOLDER: 1 = moving RIGHT increases x */
#define COLUMN_1_CM            10.0f     /* PLACEHOLDER (example from the brief, not measured) */
#define COLUMN_2_CM            20.0f     /* PLACEHOLDER */
#define COLUMN_3_CM            30.0f     /* PLACEHOLDER */
#define HOME_CM                 0.0f
#define RAIL_MIN_X_CM          -3.0f     /* PLACEHOLDER: plausible x range; outside = sensor fault */
#define RAIL_MAX_X_CM          40.0f     /* PLACEHOLDER */

/* ======================= Motor (MD10C) ======================= */
#define MOTOR_PWM_FREQ_HZ      20000u    /* MD10C accepts up to 20 kHz */
#define MOTOR_DIR_LEVEL_RIGHT      0     /* PLACEHOLDER: DIR level that moves the carriage RIGHT */
#define MOTOR_MAX_DUTY_PCT        60     /* hard cap (MS2 safety cap) */
#define MOTOR_CRUISE_DUTY_PCT     25     /* MS2 B14 shuttle used 25 % (uncoupled motor only) */
#define MOTOR_APPROACH_DUTY_PCT   15     /* slow phase near the target, UNVERIFIED */
#define MOTOR_BACKOFF_DUTY_PCT    15     /* moving away from a pressed limit */
#define MOTOR_RAMP_PCT_PER_TICK    1     /* +1 % per 5 ms tick = 0->25 % in 125 ms */
#define MOTOR_REVERSE_DEADTIME_MS 350u   /* PWM 0, stopped, before DIR may change (MS2 B14 value) */

/* ======================= Carriage motor driver: COMPILE-TIME choice only =======================
 * Never a runtime switch: the wrong driver on the hardware must not be one console typo away.
 * CONFIRMED HARDWARE (Ahmed, 2026-12-10): the carriage is the DC motor on the MD10C -> default MD10C.
 * SERVO_CR (MG996R continuous rotation on the carriage) is kept as an OPTIONAL, non-default build:
 *   cmake ... -DTEAM71_MOTOR_DRIVER=SERVO_CR  (see CMakeLists.txt). */
#define MOTOR_DRV_MD10C     1            /* brushed DC motor on a Cytron MD10C: GP16 PWM duty + GP17 DIR */
#define MOTOR_DRV_SERVO_CR  2            /* continuous-rotation MG996R: 50 Hz pulse on GP16, GP17 unused */
#ifndef TEAM71_MOTOR_DRIVER
#define TEAM71_MOTOR_DRIVER MOTOR_DRV_MD10C
#endif
#if TEAM71_MOTOR_DRIVER != MOTOR_DRV_MD10C && TEAM71_MOTOR_DRIVER != MOTOR_DRV_SERVO_CR
#error "TEAM71_MOTOR_DRIVER must be MOTOR_DRV_MD10C or MOTOR_DRV_SERVO_CR"
#endif
/* What the direction "level" (0/1) physically is, for console text: MD10C = the GP17 DIR pin level;
 * servo = the sign of the pulse offset from neutral (1 = longer pulse than neutral). */
#if TEAM71_MOTOR_DRIVER == MOTOR_DRV_SERVO_CR
#define MOTOR_DIR_LABEL "servo-sign"
#else
#define MOTOR_DIR_LABEL "GP17"
#endif

/* ======================= MG996R continuous rotation (docs/MOTOR_MG996R.md) =======================
 * NO DATASHEET for the team's unit yet: EVERY pulse width below is ASSUMED (typical hobby-servo values),
 * or POLICY (a conservative choice of ours). Neutral and deadband are trimmed at run time (`servo neutral`,
 * `servo deadband`) and saved in the flash calibration record; the safe window and the span are
 * compile-time ceilings on purpose: a console command can never make the servo faster or widen the clamp. */
#define SERVO_CR_PERIOD_US        20000u /* 50 Hz frame; ASSUMED standard hobby-servo frame */
#define SERVO_PULSE_MIN_SAFE_US    1300u /* ASSUMED/POLICY: hard clamp, well inside the usual 1000..2000 us */
#define SERVO_PULSE_MAX_SAFE_US    1700u /* ASSUMED/POLICY: hard clamp */
#define SERVO_NEUTRAL_DEFAULT_US   1500u /* ASSUMED: nominal stop pulse; every unit differs -> trim it */
#define SERVO_NEUTRAL_MIN_US       1450u /* POLICY: `servo neutral` accepts only this window */
#define SERVO_NEUTRAL_MAX_US       1550u
#define SERVO_DEADBAND_DEFAULT_US    10u /* ASSUMED: offsets this close to neutral do not turn the servo */
#define SERVO_DEADBAND_MAX_US        50u /* POLICY: `servo deadband` upper bound */
#define SERVO_MAX_SPAN_US           100u /* ASSUMED/POLICY: |pulse - neutral| at MOTOR_MAX_DUTY_PCT (slow on purpose) */
#define SERVO_TEST_HOLD_MS         2000u /* `servo test`: neutral first (prompt 3.4) */
#define SERVO_TEST_PULSE_MS         500u /* `servo test`: each small +/- offset (prompt 3.4) */
#define SERVO_TEST_DUTY_PCT          15u /* `servo test` offset uses the same mapping at this duty (= approach duty) */
_Static_assert(SERVO_PULSE_MIN_SAFE_US < SERVO_NEUTRAL_MIN_US && SERVO_NEUTRAL_MAX_US < SERVO_PULSE_MAX_SAFE_US,
               "neutral window must lie inside the safe pulse window");
_Static_assert(SERVO_NEUTRAL_MIN_US - SERVO_MAX_SPAN_US >= SERVO_PULSE_MIN_SAFE_US &&
               SERVO_NEUTRAL_MAX_US + SERVO_MAX_SPAN_US <= SERVO_PULSE_MAX_SAFE_US,
               "neutral +/- max span must stay inside the safe window (the clamp is a second line, not the plan)");
_Static_assert(SERVO_DEADBAND_MAX_US < SERVO_MAX_SPAN_US, "deadband must be smaller than the span");

/* ======================= Stall / no-progress protection (both drivers) ======================= */
#define STALL_WINDOW_MS            1500u /* POLICY: a commanded move must show progress within this window... */
#define STALL_MIN_PROGRESS_CM       1.0f /* POLICY: ...of at least this much (fresh sonar); > sonar noise margin.
                                            Slowest legitimate speed must exceed 1.0 cm / 1.5 s: bench-check. */

/* ======================= Motion / alignment ======================= */
#define MOTION_APPROACH_CM         3.0f  /* switch to approach duty within this distance */
#define MOTION_STOP_BAND_CM        0.3f  /* cut PWM when |error| <= this (coast takes the rest) */
#define MOTION_ALIGN_TOLERANCE_CM  0.5f  /* |x - target| allowed when verifying (MS2 value) */
#define MOTION_ALIGN_SAMPLES          3u /* consecutive FRESH in-tolerance samples, motor stopped */
#define MOTION_SETTLE_MS            150u /* wait after PWM 0 before verifying */
#define MOTION_MAX_CORRECTIONS        2u /* re-approaches after an overshoot before FAULT */
#define MOTION_MOVE_TIMEOUT_MS    10000u /* motor-level move timeout (MS2 value) */
#define FSM_MOVE_TIMEOUT_MS       (MOTION_MOVE_TIMEOUT_MS + 1000u) /* supervisor backstop, after motor's */
#define HOMING_TIMEOUT_MS          5000u /* time to get a plausible absolute position at boot */

/* ======================= Runtime calibration (console "cal ...", stored in flash) =======================
 * The values ABOVE (US_HOME_RAW_CM, COLUMN_n_CM, ...) are only the compile-time FALLBACK, used when
 * TEAM71_CALIBRATION_MEASURED=1 and no valid flash record exists. Normally the team calibrates at run
 * time (docs/CALIBRATION_RUNBOOK.md). The bounds below are POLICY values DERIVED from the tuning values
 * above, not measurements; each one says where it comes from. */
#define CAL_END_MARGIN_CM        MOTION_APPROACH_CM      /* home/columns at least this far inside each rail end */
#define CAL_TOL_MIN_CM           MOTION_STOP_BAND_CM     /* tolerance cannot be tighter than the PWM-cut band */
#define CAL_TOL_MAX_CM           SONAR_JUMP_MARGIN_CM    /* wider than the sonar noise margin makes no sense */
#define CAL_MIN_SPACING_FACTOR   4.0f                    /* neighbouring columns >= 4 x tolerance apart, so the
                                                            two tolerance windows (2 x tol each) never overlap */
#define CAL_RAIL_SLACK_CM        SONAR_JUMP_MARGIN_CM    /* readings this far beyond an end are still plausible */
#define CAL_JOG_DUTY_PCT         MOTOR_APPROACH_DUTY_PCT /* the slowest duty already used by the motion code */
#define CAL_JOG_PULSE_MS          250u                   /* one "cal jog" = at most this long (prompt: <= ~300 ms) */
#define CAL_JOG_MAX_CONT_MS      2000u                   /* POLICY: a flood of jog commands still stops after this */
#define CAL_FIND_STEP_MS         CAL_JOG_PULSE_MS        /* findends drives in steps of this length ... */
#define CAL_FIND_PAUSE_MS        MOTION_SETTLE_MS        /* ... with this pause (PWM 0) between steps */
#define CAL_FIND_LEG_TIMEOUT_MS  (2u * MOTION_MOVE_TIMEOUT_MS) /* one end must be found within this */
#define CAL_FIND_STALL_STEPS        5u                   /* POLICY: this many steps without sonar movement = abort
                                                            (motor uncoupled / stalled / sonar not on the carriage) */
#define CAL_MARK_SAMPLES            5u                   /* fresh samples averaged per "cal mark" / per end */
#define CAL_MARK_TIMEOUT_MS      (CAL_MARK_SAMPLES * US_PING_PERIOD_MS * 3u)
#define CAL_UNMAPPED_RIGHT_LEVEL MOTOR_DIR_LEVEL_RIGHT   /* "cal jog right" BEFORE findends: a labelled GUESS only,
                                                            never stored; every reply says the mapping is unknown */

/* ======================= Limit switches ======================= */
#define LIMIT_RELEASE_STABLE_MS      50u /* release must be continuously LOW this long (press = immediate) */
#define LIMIT_RELEASE_MAX_MS       1500u /* moving away from a pressed switch: must release in time (B14) */
#define LIMIT_STUCK_MS             3000u /* a limit active this long while IDLE and not "parked" = fault */

/* ======================= Ultrasonic (HC-SR04) ======================= */
#define US_PING_PERIOD_MS            70u /* >= 60 ms per HC-SR04 datasheet guidance; MS2 used 70 */
#define US_TRIGGER_US                12u /* >= 10 us */
#define US_ECHO_WAIT_MS              60u /* rise <= 30 ms + width <= 25 ms + margin, < ping period */
#define US_MAX_ECHO_US            25000u /* longer = TIMEOUT */
#define US_MIN_CM                   2.0f
#define US_MAX_CM                 400.0f
#define US_SOUND_CM_PER_US        0.0343f /* 20 C; calibration absorbs the rest */
#define SONAR_STALE_MS              250u /* > 3 ping periods: 70 ms cadence + one miss + jitter */
#define SONAR_MAX_SPEED_CM_S       40.0f /* fastest plausible carriage speed, for jump check */
#define SONAR_JUMP_MARGIN_CM        3.0f /* allowed noise on top of speed*dt */
#define SONAR_REBASE_COUNT            3u /* consecutive mutually-consistent "jump" samples = new baseline */

/* ======================= Camera validation (laptop over Wi-Fi) ======================= */
#define VALIDATION_TIMEOUT_MS     15000u /* legacy default, not a performance claim */
#define WIFI_CONNECT_TIMEOUT_MS   15000u
#define WIFI_SCAN_TIMEOUT_MS      10000u /* POLICY: "wifi test" SSID scan bound (a 2.4 GHz scan normally ends sooner) */
#define WIFI_BACKOFF_MIN_MS        1000u
#define WIFI_BACKOFF_MAX_MS       30000u
#define CAMERA_TCP_CONNECT_TIMEOUT_MS 3000u
#define CAMERA_SEND_TIMEOUT_MS     2000u
#define CAMERA_RECV_SLICE_MS        200u /* one bounded receive wait; task heartbeats between slices */
#define CAMERA_LINE_MAX             512u /* Pair C protocol: max line length */

/* ======================= Buzzer (GP19, passive, UNVERIFIED) ======================= */
#ifndef TEAM71_BUZZER_ENABLED
#define TEAM71_BUZZER_ENABLED 0          /* 0 = GP19 never touched; tones only simulated in the log */
#endif
#define TONE_WIN_F1_HZ   2000u
#define TONE_WIN_T1_MS    150u
#define TONE_WIN_GAP_MS   100u
#define TONE_WIN_F2_HZ   2500u
#define TONE_WIN_T2_MS    250u
#define TONE_LOSE_F1_HZ   700u
#define TONE_LOSE_T1_MS   300u
#define TONE_LOSE_GAP_MS  150u
#define TONE_LOSE_F2_HZ   500u
#define TONE_LOSE_T2_MS   400u
#define TONE_FAULT_HZ     400u
#define TONE_FAULT_MS     600u
#define TONE_TEST_HZ     1000u
#define TONE_TEST_MS      200u

/* ======================= Game rules (check against the Project 4 PDF, not provided) ======================= */
#ifndef FSM_START_OVER_ONLY_WHEN_FULL   /* host tests also build the 0 variant */
#define FSM_START_OVER_ONLY_WHEN_FULL  1 /* MS2 rule kept: "keep existing reset restrictions" */
#endif

/* ======================= Watchdog ======================= */
#define WATCHDOG_TIMEOUT_MS        1000u /* fed only when every task heartbeat is fresh */

#endif /* TUNING_H */
