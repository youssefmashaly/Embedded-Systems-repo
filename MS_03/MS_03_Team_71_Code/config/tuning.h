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
/* Drop gate re-open kicks. With a card resting on it the SG90 sometimes stalls and does not open
 * (bench 2026-12-16). A bigger pulse cannot add torque (the servo already drives at full when far
 * from its target), so during the hold the OPEN command is repeated DROP_KICK_COUNT times: a short
 * back-off of DROP_KICK_BACK_US toward CLOSED for DROP_KICK_BACK_MS, then OPEN again, giving the
 * gate a run-up to break the friction. The pulse never leaves the verified CLOSED..OPEN range and
 * the gate is OPEN for the rest of the hold. No position feedback exists: this makes opening more
 * likely, it cannot prove the gate opened. Applies to every drop (test, demo, auto, game). */
#define DROP_KICK_COUNT          3u
#define DROP_KICK_FIRST_MS     400u     /* after the open-travel estimate (DROP_SERVO_TRAVEL_MS) */
#define DROP_KICK_PERIOD_MS    700u
#define DROP_KICK_BACK_US      300u
#define DROP_KICK_BACK_MS      150u
_Static_assert(DROP_KICK_FIRST_MS + (DROP_KICK_COUNT - 1u) * DROP_KICK_PERIOD_MS + DROP_KICK_BACK_MS + 1000u
               <= DROP_HOLD_MS, "the drop gate must end the hold OPEN for at least 1 s");
/* Drop gate close pushes (bench 2026-12-16: opened but did not return fully). After every CLOSE
 * the pulse goes DROP_CLOSE_PUSH_US past CLOSED (away from OPEN) for DROP_CLOSE_PUSH_MS,
 * DROP_CLOSE_PUSHES times, then back to exactly CLOSED, which stays commanded (GP15 is never
 * switched off). Never toward OPEN, so a card waiting on the gate is not released. */
#define DROP_CLOSE_PUSH_US        50u
#define DROP_CLOSE_PUSHES          2u
#define DROP_CLOSE_PUSH_FIRST_MS 800u   /* after the CLOSE command (travel estimate 700 ms) */
#define DROP_CLOSE_PUSH_PERIOD_MS 600u
#define DROP_CLOSE_PUSH_MS       250u
_Static_assert(DROP_CLOSE_PUSH_US <= 100u, "drop close push must stay small");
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
/* EXPLICIT BENCH-ONLY RANGE. 500..999 us is outside the documented servo range.
 * The operator observed 500 us and 550 us moving the attached gate DOWN; the complete return
 * cycle remains physically unverified. GP14 still boots OFF. The flag retains its
 * older name for compatibility with existing bench instructions. */
#define RESET_SERVO_EXPERIMENTAL_600US_ENABLED 1u
#define RESET_SERVO_EXPERIMENTAL_STEP_US 50u
#define RESET_SERVO_EXPERIMENTAL_STEP_DWELL_MS 500u /* reject rapidly queued steps */
/* Records whether the complete attached cycle was physically witnessed; this is
 * diagnostic only. A confirmed, guarded bench request may run while this is 0. */
#ifndef RESET_SERVO_TEST_CYCLE_VERIFIED
#define RESET_SERVO_TEST_CYCLE_VERIFIED 0u
#endif
#define RESET_SERVO_TEST_OPEN_US 500u /* physically reached DOWN; complete return still needs observation */
#define RESET_SERVO_TEST_HOLD_MS 6000u /* DOWN hold; operator request 2026-12-16 (5 s -> 8 s -> 6 s) */
#define RESET_SERVO_TEST_SMOOTH_STEP_US 5u
#define RESET_SERVO_TEST_SMOOTH_INTERVAL_MS 30u
#define RESET_SERVO_TEST_END_INTERVAL_MS 60u /* slower first/last 50 us of OPENING and of CLOSING */
/* CLOSING (lifting the gate back to 1150 us) is the loaded direction. Bench result: the
 * faster 10 us / 30 ms return started, then stalled and jittered (needed a hand), which
 * points to a current/torque limit, not a timing bug. A slower lift keeps each step's
 * position error, and so the servo's current draw, small: 5 us every 40 ms, 60 ms in the
 * first 50 us. The slow lift stops at CLOSED - SEAT_STEP and waits SEAT_SETTLE_MS so
 * the lagging servo catches up. Then ONE 50 us step (the same size as the manual probe
 * steps) commands exactly 1150 us. A crawl into CLOSED left the loaded gate short of
 * alignment (small error = small torque). The 1150 us cap is unchanged: never above
 * CLOSED. CLOSED is then held for LOCK_MS before COMPLETED, and stays commanded after. */
#define RESET_SERVO_TEST_CLOSE_STEP_US 5u
#define RESET_SERVO_TEST_CLOSE_INTERVAL_MS 40u
#define RESET_SERVO_TEST_SEAT_STEP_US 50u
#define RESET_SERVO_TEST_SEAT_SETTLE_MS 300u
#define RESET_SERVO_TEST_LOCK_MS 2000u
/* Seat pushes: a loaded MG996R stops a little short of 1150 us (bench 2026-12-16: "did not go
 * up all the way"). During the CLOSED lock the pulse goes RESET_SERVO_SEAT_PUSH_US past CLOSED
 * for RESET_SERVO_SEAT_PUSH_MS, RESET_SERVO_SEAT_PUSHES times, then back to exactly CLOSED,
 * which is held afterwards. Set RESET_SERVO_SEAT_PUSH_US to 0 if the gate hits a hard stop. */
#define RESET_SERVO_SEAT_PUSH_US 50u
#define RESET_SERVO_SEAT_PUSHES 2u
#define RESET_SERVO_SEAT_PUSH_FIRST_MS 300u
#define RESET_SERVO_SEAT_PUSH_PERIOD_MS 700u
#define RESET_SERVO_SEAT_PUSH_MS 300u
_Static_assert(RESET_SERVO_SEAT_PUSH_US <= 100u &&
               RESET_SERVO_SEAT_PUSH_FIRST_MS + (RESET_SERVO_SEAT_PUSHES - 1u) * RESET_SERVO_SEAT_PUSH_PERIOD_MS +
               RESET_SERVO_SEAT_PUSH_MS + 300u <= RESET_SERVO_TEST_LOCK_MS,
               "seat pushes are small and end inside the CLOSED lock");
_Static_assert(RESET_SERVO_TEST_SEAT_STEP_US <= RESET_SERVO_EXPERIMENTAL_STEP_US &&
               (RESET_SERVO_CLOSED_US - RESET_SERVO_TEST_SEAT_STEP_US - RESET_SERVO_TEST_OPEN_US) %
               RESET_SERVO_TEST_CLOSE_STEP_US == 0,
               "slow lift must land exactly on CLOSED - SEAT_STEP; seat step no larger than a manual step");
_Static_assert((RESET_SERVO_CLOSED_US - RESET_SERVO_TEST_OPEN_US) % RESET_SERVO_TEST_CLOSE_STEP_US == 0 &&
               (RESET_SERVO_CLOSED_US - RESET_SERVO_TEST_OPEN_US) % RESET_SERVO_TEST_SMOOTH_STEP_US == 0,
               "reset test steps must land exactly on OPEN and CLOSED");
#define RESET_SERVO_TEST_PHASE_REPORT_MS 300u /* >= 250 ms diagnostics poll so STARTED/OPEN are visible */
#define RESET_SERVO_TRAVEL_MS    700u    /* ESTIMATE */
#define RESET_HOLD_MS           3000u    /* UNVERIFIED */
#define SERVO_MOVE_TIMEOUT_MS   2000u    /* gate "reached" must be reported within this, else FAULT */
/* MG996R RESET GP14 boots PWM OFF / SIO LOW; DROP GP15 boots at verified 2000 us CLOSED.
 * The exact attached MG996R variant's sub-1000 us capability is NOT documented/verified.
 * RESET_SERVO_MIN_SAFE_US is a legacy macro name: in the experimental build it means
 * minimum ALLOWED command, not a claim of servo or mechanism safety. */
#define RESET_SERVO_STANDARD_MIN_US 1000u
#define RESET_SERVO_EXPERIMENTAL_MIN_US 500u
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
                RESET_SERVO_EXPERIMENTAL_MIN_US == 500u &&
                RESET_SERVO_PROBE_MAX_US == RESET_SERVO_CLOSED_US),
               "500 us bench probe requires 1150 us CLOSED start, 50 us manual steps, and automatic Reset OFF");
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
                RESET_SERVO_CLOSED_US == 1150u && RESET_SERVO_TEST_SMOOTH_STEP_US <= 10u &&
                RESET_SERVO_TEST_CLOSE_STEP_US <= 10u &&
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
#define X_GROWS_TO_RIGHT        1        /* legacy two-limit calibration model; installed auto rail uses SONAR_INCREASE mapping below */
#define COLUMN_1_CM            (COLUMN1_SONAR_CM - HOME_SONAR_CM) /* legacy relative fallback only */
#define COLUMN_2_CM            (COLUMN2_SONAR_CM - HOME_SONAR_CM)
#define COLUMN_3_CM            (COLUMN3_SONAR_CM - HOME_SONAR_CM)
#define HOME_CM                 0.0f
#define RAIL_MIN_X_CM          -3.0f     /* PLACEHOLDER: plausible x range; outside = sensor fault */
#define RAIL_MAX_X_CM          40.0f     /* PLACEHOLDER */

/* ======================= Motor (MD10C) ======================= */
#define MOTOR_PWM_FREQ_HZ      20000u    /* MD10C accepts up to 20 kHz */
#define MOTOR_DIR_LEVEL_RIGHT      1     /* physically observed B=GP17=1 moves RIGHT toward HOME */
#define MOTOR_DIR_LEVEL_SONAR_INCREASE 0 /* physically observed A=GP17=0 moves LEFT toward larger target echoes */
#define MOTOR_DIR_LEVEL_FAR MOTOR_DIR_LEVEL_SONAR_INCREASE /* GP18 is at the far LEFT end */
_Static_assert(MOTOR_DIR_LEVEL_RIGHT != MOTOR_DIR_LEVEL_SONAR_INCREASE,
               "physical RIGHT and increasing sonar must use opposite GP17 levels");
#ifndef MOTOR_HOME_LIMIT_INSTALLED
#define MOTOR_HOME_LIMIT_INSTALLED 0u /* GP20 NC input; set only after wiring and open-wire test */
#endif
#define RAIL_SINGLE_FAR_LIMIT 1u
#define RAIL_TWO_LIMITS 2u
#ifndef RAIL_LIMIT_CONFIGURATION
#define RAIL_LIMIT_CONFIGURATION RAIL_SINGLE_FAR_LIMIT
#endif
_Static_assert(RAIL_LIMIT_CONFIGURATION == RAIL_SINGLE_FAR_LIMIT ||
               RAIL_LIMIT_CONFIGURATION == RAIL_TWO_LIMITS, "invalid rail limit configuration");
_Static_assert(RAIL_LIMIT_CONFIGURATION != RAIL_TWO_LIMITS || MOTOR_HOME_LIMIT_INSTALLED,
               "two-limit rail mode requires GP20 NC input");
#define AUTO_RAIL_START_DUTY_PCT 20u /* legacy nominal only; time-assisted rail uses captured cruise duty */
#define AUTO_RAIL_APPROACH_DUTY_PCT 15u /* legacy nominal only; time-assisted rail uses captured approach duty */
#define AUTO_RAIL_ARM_LEASE_MS 10000u
#define AUTO_RAIL_MANUAL_REFERENCE_LEASE_MS 60000u /* one operator-confirmed timed move */
/* Player game (web PLAY tab). While a game is active the tracked position does not
 * expire (only the game moves the carriage); STOP or any fault ends the game.
 * After the 9th drop the carriage waits AUTO_RAIL_GAME_HOME_DELAY_MS (on-screen
 * warning), then runs one timed RIGHT move HOME. */
#define AUTO_RAIL_GAME_DROPS_PER_COLUMN 3u
#define AUTO_RAIL_GAME_HOME_DELAY_MS 5000u
#define AUTO_RAIL_HOME_WITNESS_MIN_CM 2.00f /* requested measured HOME acceptance band */
#define AUTO_RAIL_HOME_WITNESS_MAX_CM 2.30f
#define AUTO_RAIL_SUPERVISED_LEFT_MAX_ON_MS 15000u /* C1/C2 sonar mode or manual-HOME timed C2; GP18 and link stop PWM */
#define AUTO_RAIL_TIMED_HOME_C2_EXTRA_ON_MS 5000u /* +1000 ms after the prior +4000 ms trial; supervised empirical adjustment only */
#define AUTO_RAIL_TIMED_HOME_C1_EXTRA_ON_MS 2000u /* +1000 ms after the +1000 ms trial; HOME->C1 */
/* C1->HOME: bench 2026-12-16, 3000 was 0.5 s too long. Because C2->C1 = r2-r1 and
 * C3->C1 = r3-r1, this also lengthens both by 0.5 s -- exactly what the bench asked for. */
#define AUTO_RAIL_TIMED_C1_HOME_EXTRA_ON_MS 2500u
/* HOME<->C3 timed trial. C3 has no measured speed of its own: its base time is the
 * straight line through the physically confirmed HOME->C1 and HOME->C2 timed plans,
 * extended to C3. These extras are operator-tuned additions on top of that base.
 * GP18 sits just beyond C3: a LEFT overshoot trips it and PWM stops (fault latched). */
#define AUTO_RAIL_TIMED_HOME_C3_EXTRA_ON_MS 3000u /* C3 model point; C1->C3, C2->C3, C3->Cx and the
                                                     * LEFT RETREAT return all rest on it (bench-good) */
/* HOME->C3 route only (bench 2026-12-16: +0.5 s). Does not move the C3 model point. */
#define AUTO_RAIL_TIMED_HOME_C3_ROUTE_EXTRA_ON_MS 500
#define AUTO_RAIL_TIMED_C3_HOME_EXTRA_ON_MS 3000u /* bench: +2000 was 1 s short of HOME */
#define AUTO_RAIL_TIMED_C2_HOME_EXTRA_ON_MS AUTO_RAIL_TIMED_HOME_C2_EXTRA_ON_MS /* confirmed mirror */
/* Timing model for ANY timed route. Every column has a LEFT time from HOME
 * (HOME->Ck total, confirmed) and a RIGHT time to HOME (Ck->HOME total, confirmed).
 * Ci->Cj LEFT = LEFT(Cj) - LEFT(Ci); Cj->Ci RIGHT = RIGHT(Cj) - RIGHT(Ci); between
 * columns the two time scales are interpolated linearly. The extras below are
 * operator corrections for one column-to-column route only (0 = model as is), signed
 * (negative = shorter). Bench 2026-12-16, all six routes run: C1->C2, C2->C3, C1->C3
 * good; C2->C1 and C3->C1 +0.5 s (supplied by the C1->HOME change, NOT repeated here);
 * C3->C2 0.5 s too long. */
#define AUTO_RAIL_TIMED_C1_C2_EXTRA_ON_MS 0
#define AUTO_RAIL_TIMED_C1_C3_EXTRA_ON_MS 0
#define AUTO_RAIL_TIMED_C2_C3_EXTRA_ON_MS 0
#define AUTO_RAIL_TIMED_C2_C1_EXTRA_ON_MS 0
#define AUTO_RAIL_TIMED_C3_C1_EXTRA_ON_MS 0
#define AUTO_RAIL_TIMED_C3_C2_EXTRA_ON_MS (-500)
/* GP18 automatic return. GP18 still cuts PWM and latches FAULT_LIMIT_RIGHT exactly as
 * before. If the rail position was known (operator reference or completed tracked run),
 * the motor-on time decides where the carriage was (HOME/C1/C2/C3/PAST_C3) and, after a
 * pause, ONE timed RIGHT run of the matching return time is made. Operator observed
 * GP18 about 4.2 s of motor time past the modelled C3 (bench). A trip well before C3 is a hand
 * press: the return waits for GP18 to be released.
 * LEFT RETREAT (limit seek): from the known position drive LEFT past C3 until GP18
 * trips, for at most C3 + AUTO_RAIL_LIMIT_SEEK_PAST_C3_MAX_MS of motor-on time (no
 * GP18 by then = PWM off, fault, no return). On the trip the same automatic return
 * runs for the C3->HOME time + the measured time past C3. Every trip estimate is
 * clamped to C3 + that allowance (short is safer: there is no HOME switch). */
#define AUTO_RAIL_LIMIT_SEEK_PAST_C3_MAX_MS 6000u /* bench 2026-12-16: 4000 stopped ~0.2 s before GP18 clicked */
#define AUTO_RAIL_LIMIT_SEEK_MAX_ON_MS 38000u
#define AUTO_RAIL_LIMIT_SEEK_MOVE_TIMEOUT_MS 40000u
/* Signed correction (ms) to the automatic return after LEFT RETREAT reaches GP18, by
 * where the retreat started. Bench 2026-12-16: from C1 the return ended 0.5 s too
 * close to HOME; from C3 it needs 0.3 s more RIGHT. HOME/C2 starts: model as is. */
#define AUTO_RAIL_SEEK_RETURN_FROM_HOME_EXTRA_ON_MS 0
#define AUTO_RAIL_SEEK_RETURN_FROM_C1_EXTRA_ON_MS (-500)
#define AUTO_RAIL_SEEK_RETURN_FROM_C2_EXTRA_ON_MS 0
#define AUTO_RAIL_SEEK_RETURN_FROM_C3_EXTRA_ON_MS 300
_Static_assert(AUTO_RAIL_LIMIT_SEEK_MAX_ON_MS + 1000u <= AUTO_RAIL_LIMIT_SEEK_MOVE_TIMEOUT_MS,
               "limit seek wall deadline must cover its motor-on bound");
#define AUTO_RAIL_GP18_AT_LIMIT_MARGIN_MS 2000u /* LEFT trip within this of C3 = carriage on the switch */
#define AUTO_RAIL_GP18_RETURN_DELAY_MS 1500u    /* PWM-off pause (> reversal dead time) before the return */
#define AUTO_RAIL_GP18_RELEASE_WAIT_MS 15000u   /* hand press not released in time: no return */
#define AUTO_RAIL_GP18_RELEASE_MAX_ON_MS 2000u  /* GP18 must clear within this RIGHT motor-on time */
#define AUTO_RAIL_GP18_RETURN_MAX_ON_MS 38000u  /* C3 return + seek allowance past C3 + margin */
#define AUTO_RAIL_GP18_RETURN_MOVE_TIMEOUT_MS 40000u
_Static_assert(AUTO_RAIL_GP18_RETURN_MAX_ON_MS + 1000u <= AUTO_RAIL_GP18_RETURN_MOVE_TIMEOUT_MS,
               "GP18 return wall deadline must cover its motor-on bound");
#define AUTO_RAIL_TIMED_C3_MAX_ON_MS 32000u /* bound for routes touching C3 (HOME->C3 ~29.7 s at 0.75 cm/s) */
#define AUTO_RAIL_TIMED_C3_MOVE_TIMEOUT_MS 34000u
_Static_assert(AUTO_RAIL_TIMED_C3_MAX_ON_MS + 1000u <= AUTO_RAIL_TIMED_C3_MOVE_TIMEOUT_MS,
               "C3 wall deadline must cover motor-on bound plus reversal dead time");
#define AUTO_RAIL_TIMED_HOME_C2_MAX_ON_MS 16000u /* route-specific bound after supervised +5 s trials; GP18 and link remain live */
_Static_assert(AUTO_RAIL_TIMED_HOME_C2_EXTRA_ON_MS < AUTO_RAIL_SUPERVISED_LEFT_MAX_ON_MS,
               "HOME to C2 adjustment must fit within the motor watchdog");
#define AUTO_RAIL_SUPERVISED_LEFT_MOVE_TIMEOUT_MS 17000u /* independent wall deadline for a timed trial */
_Static_assert(AUTO_RAIL_TIMED_HOME_C2_MAX_ON_MS < AUTO_RAIL_SUPERVISED_LEFT_MOVE_TIMEOUT_MS,
               "HOME to C2 motor-on bound must fit inside the wall deadline");
_Static_assert(AUTO_RAIL_SUPERVISED_LEFT_MAX_ON_MS < AUTO_RAIL_SUPERVISED_LEFT_MOVE_TIMEOUT_MS,
               "supervised move needs time for stopped sonar verification");
#define AUTO_RAIL_STALL_WINDOW_MS 1500u
#define AUTO_RAIL_STALL_MAX_WINDOW_MS 4000u /* scaled from measured speed, still bounded */
#define AUTO_RAIL_STALL_PROGRESS_CM 0.4f
#define AUTO_RAIL_WRONG_WAY_CM 0.3f
#define AUTO_RAIL_SUPERVISED_WRONG_WAY_CM 0.60f /* HOME's observed 0.30 cm jitter is not motion */
#define AUTO_RAIL_SUPERVISED_WRONG_WAY_SAMPLES 2u
#define AUTO_RAIL_VERIFY_SPREAD_CM 0.20f /* stopped echoes must agree before ARRIVED */
#define AUTO_RAIL_HOME_WINDOW_SAMPLES 9u /* stationary witness: do not reject one short echo */
#define AUTO_RAIL_HOME_MIN_INLIERS 5u /* fresh echoes inside the narrow HOME acceptance band */
#define AUTO_RAIL_HOME_SPREAD_CM 0.30f /* requested 2.00..2.30 HOME band; C1 remains separate */
#define AUTO_RAIL_SENSOR_PAUSE_MS 250u /* PWM off after one bad echo; fault unless fresh echoes recover */
#define AUTO_RAIL_CAL_MIN_ON_MS 300u
#define AUTO_RAIL_CAL_MIN_TRAVEL_CM 0.60f /* 0.3 cm reported jog is within observed stationary jitter */
#define AUTO_RAIL_CAL_SETTLE_SPREAD_CM 0.25f
#define AUTO_RAIL_CAL_MIN_SPEED_CM_S 0.15f
#define AUTO_RAIL_CAL_MAX_SPEED_CM_S 10.0f
#define AUTO_RAIL_CAL_MAX_COAST_CM 0.60f /* beyond this, stop calibration cannot be trusted */
#define AUTO_RAIL_CAL_CAPTURE_WINDOW_MS 30000u
_Static_assert(AUTO_RAIL_HOME_MIN_INLIERS <= AUTO_RAIL_HOME_WINDOW_SAMPLES,
               "HOME witness needs enough samples");
#define JOG_DUTY_MIN_PCT 20u
#define JOG_DUTY_MAX_PCT 40u
#define JOG_DUTY_STEP_PCT 5u
#define JOG_LEASE_MS 400u /* website renews every 80 ms; loss of input stops PWM */
#define JOG_MAX_ON_MS 4000u /* hard watchdog; release or lease loss stops earlier */
#define JOG_START_MIN_CM 7.00f /* central commissioning window around C2 */
#define JOG_START_MAX_CM 12.00f
#define JOG_TRAVEL_MIN_CM 6.00f
#define JOG_TRAVEL_MAX_CM 13.50f /* clearance from GP18 near 16.30 */
#define JOG_MAX_DELTA_CM 2.00f /* central test only; absolute 6..13.5 cm bound remains */
#define JOG_WRONG_WAY_CM 0.60f /* observed 0.3 cm opposite blip is not reliable direction evidence */
#define JOG_WRONG_WAY_WITNESSES 3u /* consecutive fresh filtered echoes */
#define JOG_NO_PROGRESS_CM 0.20f
#define JOG_NO_PROGRESS_MS 2500u
#define JOG_SETTLE_MS 300u
#define AUTO_RAIL_SEQUENCE_PAUSE_MS 500u
#define MOTOR_MAX_DUTY_PCT        60     /* hard cap (MS2 safety cap) */
#define MOTOR_CRUISE_DUTY_PCT     25     /* MS2 B14 shuttle used 25 % (uncoupled motor only) */
#define MOTOR_APPROACH_DUTY_PCT   15     /* slow phase near the target, UNVERIFIED */
#define MOTOR_BACKOFF_DUTY_PCT    15     /* moving away from a pressed limit */
#define MOTOR_RAMP_PCT_PER_TICK    1     /* +1 % per 5 ms tick = 0->25 % in 125 ms */
#define MOTOR_REVERSE_DEADTIME_MS 350u   /* PWM 0, stopped, before DIR may change (MS2 B14 value) */
/* MD10C feedback motion. Geometry and stopping remain unverified until rail tests. */
#define MOTOR_SOFTWARE_MAX_CM   18.0f
#define MOTOR_SONAR_STOP_BAND_CM 0.10f  /* provisional; measured coast may exceed this */
#define MOTOR_SONAR_HOME_TOLERANCE_CM 0.10f
#define MOTOR_SONAR_C1_TOLERANCE_CM   0.10f /* HOME and C1 acceptance regions cannot overlap */
#define MOTOR_SONAR_C2_TOLERANCE_CM   0.50f /* TA-requested initial allowance; powered coast unverified */
#define MOTOR_SONAR_C3_TOLERANCE_CM   0.10f /* 16.10..16.30 cm, GP18 LOW still required */
#define MOTOR_SONAR_HYSTERESIS_CM     0.05f
#define MOTOR_SONAR_ALIGN_TOLERANCE_CM MOTOR_SONAR_C1_TOLERANCE_CM /* legacy fallback */
/* Manual bench position witness only. Powered C3 stopping remains unverified. */
#define MANUAL_DEMO_TOLERANCE_CM MOTOR_SONAR_C2_TOLERANCE_CM
#define MANUAL_DEMO_SPREAD_CM    0.15f
#define MANUAL_DEMO_FRESH_ECHOES 3u
#define MANUAL_DEMO_C1_TOLERANCE_CM 0.10f /* narrower than the 0.60 cm HOME/C1 gap */
#define MANUAL_DEMO_C1_SPREAD_CM    0.10f
#define MANUAL_DEMO_HYSTERESIS_CM MOTOR_SONAR_HYSTERESIS_CM
#define MANUAL_DEMO_C3_MIN_CM      16.00f /* inclusive filtered AND raw echo band */
#define MANUAL_DEMO_C3_MAX_CM      16.30f /* GP18 LOW and no fault still required */
#define MOTOR_SONAR_MARK_MIN_X_CM 0.40f /* permit recording C1=0.60 cm, reject near-HOME alias */
#define MOTOR_SONAR_CONFIG_MATCH_CM 0.25f /* survey must agree with persisted nominal echoes before motion */
#ifndef MOTOR_SONAR_TARGETS_VERIFIED
#define MOTOR_SONAR_TARGETS_VERIFIED 0u /* all targets remain provisional until repeatability and stopping tests */
#endif
#ifndef MOTOR_SONAR_NEAR_TARGETS_VERIFIED
#define MOTOR_SONAR_NEAR_TARGETS_VERIFIED 0u /* full HOME/C1 routes blocked; supervised LEFT-only C1 trial remains guarded */
#endif
#define MOTOR_MAX_ON_MS        9000u    /* watchdog only: never position estimation */
#define MOTOR_TRAVEL_MARGIN_CM   1.0f   /* fault outside -1..19 cm measured position */
#define HOME_CAL_SPREAD_CM       0.5f   /* three fresh HOME readings must agree this closely */
#define SONAR_WITNESS_MIN_CM     2.0f   /* manually move carriage about 4 cm, motor power OFF */
#define SONAR_WITNESS_MAX_CM     6.0f
#define MOTOR_COAST_CM           0.0f   /* measured stopping distance at approach duty; fill after bench test */
#define MOTOR_STOPPING_DISTANCE_VERIFIED 0u /* set only after powered stopping measurements, especially C3 */
#ifndef MOTOR_DIRECTION_VERIFIED
#define MOTOR_DIRECTION_VERIFIED  1     /* operator observed attached carriage: A=GP17=0 LEFT, B=GP17=1 RIGHT; confirm sonar sign during commissioning */
#endif
#ifndef MOTOR_END_PROTECTION_VERIFIED
#define MOTOR_END_PROTECTION_VERIFIED 0 /* set to 1 only after independent rail end protection and cutoff check */
#endif
/* In SINGLE_FAR_LIMIT mode this flag means the operator has physically verified
 * a suitable HOME boundary and an independent 12 V cutoff. It never means a
 * second switch exists. Firmware cannot sense or certify that external cutoff. */
_Static_assert(!MOTOR_END_PROTECTION_VERIFIED ||
               RAIL_LIMIT_CONFIGURATION == RAIL_SINGLE_FAR_LIMIT || MOTOR_HOME_LIMIT_INSTALLED,
               "two-limit protection requires the GP20 HOME NC input");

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
/* Loudness: the drive is already a 50 % square wave (the most a GPIO can give a passive buzzer), so
 * the tones sit in the 1.8-2.8 kHz band where small passive buzzers resonate (loudest), and last longer.
 * Was: win 2000/2500 Hz 150/250 ms, lose 700/500 Hz (quiet), fault 400 Hz, camera 1000 Hz, test 2000 Hz.
 * Resonance of this HW-508 NOT measured: try "buzz test" (2500 Hz) / "buzz win" / "buzz lose". */
#define TONE_WIN_F1_HZ   2300u
#define TONE_WIN_T1_MS    220u
#define TONE_WIN_GAP_MS    80u
#define TONE_WIN_F2_HZ   2800u
#define TONE_WIN_T2_MS    550u
#define TONE_LOSE_F1_HZ  2400u           /* falling "try again" pair, still near resonance */
#define TONE_LOSE_T1_MS   400u
#define TONE_LOSE_GAP_MS  120u
#define TONE_LOSE_F2_HZ  1800u
#define TONE_LOSE_T2_MS   700u
#define TONE_FAULT_HZ    1800u
#define TONE_FAULT_MS     700u
#define TONE_CAMERA_HZ   2200u
#define TONE_CAMERA_MS    150u
#define TONE_CAMERA_GAP_MS 120u
#define TONE_TEST_HZ     2500u
#define TONE_TEST_MS      300u

/* ======================= Game rules (check against the Project 4 PDF, not provided) ======================= */
#ifndef FSM_START_OVER_ONLY_WHEN_FULL   /* host tests also build the 0 variant */
#define FSM_START_OVER_ONLY_WHEN_FULL  1 /* MS2 rule kept: "keep existing reset restrictions" */
#endif

/* ======================= Watchdog ======================= */
#define WATCHDOG_TIMEOUT_MS        1000u /* fed only when every task heartbeat is fresh */

#endif /* TUNING_H */
