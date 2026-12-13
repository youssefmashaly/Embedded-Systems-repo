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

/* ======================= Gate servos (SG90 drop + MG996R reset, slice 7, 50 Hz) ======================= */
#define SERVO_PWM_PERIOD_US    20000u    /* 50 Hz */
#define SERVO_CAL_CENTER_US     1500u    /* uncoupled identification start; not an angle claim */
#define SERVO_CAL_STEP_US         50u    /* maximum change per operator step */
#define DROP_SERVO_CLOSED_US    2000u /* GP15 SG90: physically observed closed */
#define DROP_SERVO_OPEN_US      1000u /* physically observed opening LEFT */
#define DROP_SERVO_ENDPOINTS_VERIFIED 1u /* observed on the attached drop mechanism */
#define DROP_SERVO_MIN_SAFE_US  1000u
#define DROP_SERVO_MAX_SAFE_US  2000u
#define DROP_SERVO_TRAVEL_MS     700u    /* ESTIMATE; no position feedback exists */
#define DROP_HOLD_MS            5000u    /* project brief */
#define RESET_SERVO_CLOSED_US   1150u /* GP14 attached gate: physically observed CLOSED; never sent at boot */
#define RESET_SERVO_OPEN_US     RESET_SERVO_CLOSED_US /* OPEN remains UNVERIFIED; no automatic reset */
#define RESET_SERVO_ENDPOINTS_VERIFIED 0u
#define RESET_SERVO_FINE_STEP_US 25u /* standard-mode reset probe step; experimental mode uses 50 us */
/* Attached MG996R: keep both disabled until the servo type and DOWN travel are verified.
 * PROBE permits only explicit guarded rservo cal start <us>/25-or-50-us steps. AUTO permits
 * game reset/test after measured endpoints are compiled in. Neither flag is a physical sensor. */
#define RESET_SERVO_ATTACHED_PROBE_ENABLED 1u
#ifndef RESET_SERVO_POSITIONAL_VERIFIED
#define RESET_SERVO_POSITIONAL_VERIFIED 0u
#endif
#ifndef RESET_SERVO_DOWN_TRAVEL_VERIFIED
#define RESET_SERVO_DOWN_TRAVEL_VERIFIED 0u
#endif
#define RESET_SERVO_AUTOMATIC_ENABLED 0u
/* EXPLICIT BENCH-ONLY RANGE. 600..999 us is outside the documented servo range.
 * The operator observed 600 us moving the attached gate DOWN; the automatic return
 * cycle remains physically unverified. GP14 still boots OFF. */
#define RESET_SERVO_EXPERIMENTAL_600US_ENABLED 1u
#define RESET_SERVO_EXPERIMENTAL_STEP_US 50u
#define RESET_SERVO_EXPERIMENTAL_STEP_DWELL_MS 500u /* reject rapidly queued steps */
/* Records whether the complete attached cycle was physically witnessed; this is
 * diagnostic only. A confirmed, guarded bench request may run while this is 0. */
#ifndef RESET_SERVO_TEST_CYCLE_VERIFIED
#define RESET_SERVO_TEST_CYCLE_VERIFIED 0u
#endif
#define RESET_SERVO_TEST_OPEN_US 600u
#define RESET_SERVO_TEST_HOLD_MS 5000u
#define RESET_SERVO_TEST_PHASE_REPORT_MS 300u /* >= 250 ms diagnostics poll so STARTED/OPEN are visible */
#define RESET_SERVO_TRAVEL_MS    700u    /* ESTIMATE */
#define RESET_HOLD_MS           3000u    /* UNVERIFIED */
#define SERVO_MOVE_TIMEOUT_MS   2000u    /* gate "reached" must be reported within this, else FAULT */
/* MG996R RESET GP14 boots PWM OFF / SIO LOW; DROP GP15 boots at verified 2000 us CLOSED.
 * The exact attached MG996R variant's sub-1000 us capability is NOT documented/verified.
 * RESET_SERVO_MIN_SAFE_US is a legacy macro name: in the experimental build it means
 * minimum ALLOWED command, not a claim of servo or mechanism safety. */
#define RESET_SERVO_STANDARD_MIN_US 1000u
#define RESET_SERVO_EXPERIMENTAL_MIN_US 600u
#define RESET_SERVO_EXPERIMENTAL_MAX_US RESET_SERVO_CLOSED_US /* never command UP of CLOSED */
#if RESET_SERVO_EXPERIMENTAL_600US_ENABLED
#define RESET_SERVO_MIN_SAFE_US RESET_SERVO_EXPERIMENTAL_MIN_US
#define RESET_SERVO_PROBE_MAX_US RESET_SERVO_EXPERIMENTAL_MAX_US
#else
#define RESET_SERVO_MIN_SAFE_US RESET_SERVO_STANDARD_MIN_US
#define RESET_SERVO_PROBE_MAX_US RESET_SERVO_MAX_SAFE_US
#endif
#define RESET_SERVO_MAX_SAFE_US 2000u
#define RESET_SERVO_KNOWN_UP_STALL_US 1500u /* observed on the ATTACHED gate; never probe this pulse */
#define RSERVO_TEST_HOLD_MS     RESET_HOLD_MS /* bench test exercises the full 3 s reset hold */
_Static_assert(RESET_SERVO_MIN_SAFE_US <= RESET_SERVO_CLOSED_US && RESET_SERVO_CLOSED_US <= RESET_SERVO_MAX_SAFE_US &&
               RESET_SERVO_MIN_SAFE_US <= RESET_SERVO_OPEN_US && RESET_SERVO_OPEN_US <= RESET_SERVO_MAX_SAFE_US,
               "reset servo defaults inside the safe window");
_Static_assert(DROP_SERVO_MIN_SAFE_US <= DROP_SERVO_CLOSED_US && DROP_SERVO_CLOSED_US <= DROP_SERVO_MAX_SAFE_US &&
               DROP_SERVO_MIN_SAFE_US <= DROP_SERVO_OPEN_US && DROP_SERVO_OPEN_US <= DROP_SERVO_MAX_SAFE_US &&
               SERVO_CAL_STEP_US == 50u, "drop servo center and step inside safe limits");
_Static_assert(!DROP_SERVO_ENDPOINTS_VERIFIED || DROP_SERVO_CLOSED_US != DROP_SERVO_OPEN_US,
               "verified drop endpoints must differ");
_Static_assert(!RESET_SERVO_ENDPOINTS_VERIFIED || RESET_SERVO_CLOSED_US != RESET_SERVO_OPEN_US,
               "verified reset endpoints must differ");
_Static_assert(RESET_SERVO_FINE_STEP_US == 25u, "reset fine probe step must be 25 us");
_Static_assert(RESET_SERVO_EXPERIMENTAL_600US_ENABLED == 0u ||
               RESET_SERVO_EXPERIMENTAL_600US_ENABLED == 1u,
               "experimental reset flag must be 0 or 1");
_Static_assert(!RESET_SERVO_EXPERIMENTAL_600US_ENABLED ||
               (RESET_SERVO_ATTACHED_PROBE_ENABLED && !RESET_SERVO_AUTOMATIC_ENABLED &&
                !RESET_SERVO_ENDPOINTS_VERIFIED && RESET_SERVO_CLOSED_US == 1150u &&
                RESET_SERVO_EXPERIMENTAL_STEP_US == 50u &&
                RESET_SERVO_EXPERIMENTAL_MIN_US == 600u &&
                RESET_SERVO_PROBE_MAX_US == RESET_SERVO_CLOSED_US),
               "600 us bench probe requires 1150 us CLOSED start, 50 us steps, and automatic Reset OFF");
_Static_assert(!RESET_SERVO_AUTOMATIC_ENABLED || RESET_SERVO_OPEN_US < RESET_SERVO_CLOSED_US,
               "automatic reset must open DOWN by decreasing pulse width");
_Static_assert(!RESET_SERVO_AUTOMATIC_ENABLED ||
               (RESET_SERVO_ENDPOINTS_VERIFIED && RESET_SERVO_POSITIONAL_VERIFIED &&
                RESET_SERVO_DOWN_TRAVEL_VERIFIED),
               "automatic reset requires positional type, DOWN travel, and endpoint verification");
_Static_assert(!RESET_SERVO_TEST_CYCLE_VERIFIED ||
               (RESET_SERVO_POSITIONAL_VERIFIED && RESET_SERVO_DOWN_TRAVEL_VERIFIED &&
                RESET_SERVO_EXPERIMENTAL_600US_ENABLED && !RESET_SERVO_AUTOMATIC_ENABLED &&
                RESET_SERVO_TEST_OPEN_US == RESET_SERVO_EXPERIMENTAL_MIN_US &&
                RESET_SERVO_CLOSED_US == 1150u && RESET_SERVO_EXPERIMENTAL_STEP_US == 50u &&
                RESET_SERVO_EXPERIMENTAL_STEP_DWELL_MS >= 500u),
               "reset bench cycle needs witnessed positional DOWN and return travel; automatic game Reset remains OFF");

/* ======================= Calibration (ultrasonic -> carriage position) =======================
 * Logical position x (cm) = US_DISTANCE_SIGN * (raw_cm - US_HOME_RAW_CM).
 * x = 0 is "home". x grows toward the RIGHT end if X_GROWS_TO_RIGHT = 1.
 * ALL VALUES BELOW ARE PLACEHOLDERS. Until the team measures them and sets
 * TEAM71_CALIBRATION_MEASURED to 1, the motor task stays in CALIBRATION_REQUIRED
 * and refuses every move (no blind driving toward an unknown end). */
#ifndef TEAM71_CALIBRATION_MEASURED
#define TEAM71_CALIBRATION_MEASURED 0
#endif
#ifndef HOME_SONAR_CM
#define HOME_SONAR_CM           2.30f    /* measured nominal ABSOLUTE echo; physical HOME still re-referenced */
#endif
#ifndef COLUMN1_SONAR_CM
#define COLUMN1_SONAR_CM        2.90f    /* measured nominal ABSOLUTE echo, NOT HOME + 2.90 */
#endif
#ifndef COLUMN2_SONAR_CM
#define COLUMN2_SONAR_CM        9.90f
#endif
#ifndef COLUMN3_SONAR_CM
#define COLUMN3_SONAR_CM       16.20f /* observed reachable manual nominal; powered stop UNVERIFIED */
#endif
#define US_HOME_RAW_CM          HOME_SONAR_CM /* legacy optional-driver fallback */
#define US_DISTANCE_SIGN        1.0f     /* LEGACY optional-driver fallback; MD10C verifies sign via USB */
#define X_GROWS_TO_RIGHT        1        /* PLACEHOLDER: 1 = moving RIGHT increases x */
#define COLUMN_1_CM            (COLUMN1_SONAR_CM - HOME_SONAR_CM) /* legacy relative fallback only */
#define COLUMN_2_CM            (COLUMN2_SONAR_CM - HOME_SONAR_CM)
#define COLUMN_3_CM            (COLUMN3_SONAR_CM - HOME_SONAR_CM)
#define HOME_CM                 0.0f
#define RAIL_MIN_X_CM          -3.0f     /* PLACEHOLDER: plausible x range; outside = sensor fault */
#define RAIL_MAX_X_CM          40.0f     /* PLACEHOLDER */

/* ======================= Motor (MD10C) ======================= */
#define MOTOR_PWM_FREQ_HZ      20000u    /* MD10C accepts up to 20 kHz */
#define MOTOR_DIR_LEVEL_RIGHT      0     /* PROVISIONAL: unloaded DIR=0 looked RIGHT; verify actual carriage + rising sonar before flag=1 */
#define MOTOR_MAX_DUTY_PCT        60     /* hard cap (MS2 safety cap) */
#define MOTOR_CRUISE_DUTY_PCT     25     /* MS2 B14 shuttle used 25 % (uncoupled motor only) */
#define MOTOR_APPROACH_DUTY_PCT   15     /* slow phase near the target, UNVERIFIED */
#define MOTOR_BACKOFF_DUTY_PCT    15     /* moving away from a pressed limit */
#define MOTOR_RAMP_PCT_PER_TICK    1     /* +1 % per 5 ms tick = 0->25 % in 125 ms */
#define MOTOR_REVERSE_DEADTIME_MS 350u   /* PWM 0, stopped, before DIR may change (MS2 B14 value) */
/* MD10C feedback motion. Geometry and stopping remain unverified until rail tests. */
#define MOTOR_SOFTWARE_MAX_CM   18.0f
#define MOTOR_SONAR_STOP_BAND_CM 0.10f  /* provisional; measured coast may exceed this */
#define MOTOR_SONAR_ALIGN_TOLERANCE_CM 0.20f /* less than half the 0.60 cm HOME-C1 gap; NOT proven achievable */
/* Manual bench position witness only. Powered C3 stopping remains unverified. */
#define MANUAL_DEMO_TOLERANCE_CM 0.15f
#define MANUAL_DEMO_SPREAD_CM    0.15f
#define MANUAL_DEMO_FRESH_ECHOES 3u
#define MANUAL_DEMO_C1_TOLERANCE_CM 0.10f /* narrower than the 0.60 cm HOME/C1 gap */
#define MANUAL_DEMO_C1_SPREAD_CM    0.10f
#define MANUAL_DEMO_C3_MIN_CM      16.00f /* inclusive filtered AND raw echo band */
#define MANUAL_DEMO_C3_MAX_CM      16.30f /* GP18 LOW and no fault still required */
#define MOTOR_SONAR_MARK_MIN_X_CM 0.40f /* permit recording C1=0.60 cm, reject near-HOME alias */
#define MOTOR_SONAR_CONFIG_MATCH_CM 0.25f /* survey must agree with persisted nominal echoes before motion */
#ifndef MOTOR_SONAR_TARGETS_VERIFIED
#define MOTOR_SONAR_TARGETS_VERIFIED 0u /* all targets remain provisional until repeatability and stopping tests */
#endif
#ifndef MOTOR_SONAR_NEAR_TARGETS_VERIFIED
#define MOTOR_SONAR_NEAR_TARGETS_VERIFIED 0u /* HOME and C1 automatic travel forbidden until real repeatability/coast checks */
#endif
#define MOTOR_MAX_ON_MS        9000u    /* watchdog only: never position estimation */
#define MOTOR_TRAVEL_MARGIN_CM   1.0f   /* fault outside -1..19 cm measured position */
#define HOME_CAL_SPREAD_CM       0.5f   /* three fresh HOME readings must agree this closely */
#define SONAR_WITNESS_MIN_CM     2.0f   /* manually move carriage about 4 cm, motor power OFF */
#define SONAR_WITNESS_MAX_CM     6.0f
#define MOTOR_COAST_CM           0.0f   /* measured stopping distance at approach duty; fill after bench test */
#ifndef MOTOR_DIRECTION_VERIFIED
#define MOTOR_DIRECTION_VERIFIED  0     /* set to 1 only after uncoupled direction check */
#endif
#ifndef MOTOR_END_PROTECTION_VERIFIED
#define MOTOR_END_PROTECTION_VERIFIED 0 /* set to 1 only after independent rail end protection and cutoff check */
#endif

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
#define FSM_MOVE_TIMEOUT_MS       (MOTION_MOVE_TIMEOUT_MS + 1000u) /* supervisor backstop */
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
#define TEAM71_BUZZER_ENABLED 1          /* B18: passive HW-508, GP19 via 330 ohm resistor */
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
#define TONE_CAMERA_HZ    1000u
#define TONE_CAMERA_MS    120u
#define TONE_CAMERA_GAP_MS 120u
#define TONE_TEST_HZ     2000u
#define TONE_TEST_MS      200u

/* ======================= Game rules (check against the Project 4 PDF, not provided) ======================= */
#ifndef FSM_START_OVER_ONLY_WHEN_FULL   /* host tests also build the 0 variant */
#define FSM_START_OVER_ONLY_WHEN_FULL  1 /* MS2 rule kept: "keep existing reset restrictions" */
#endif

/* ======================= Watchdog ======================= */
#define WATCHDOG_TIMEOUT_MS        1000u /* fed only when every task heartbeat is fresh */

#endif /* TUNING_H */
