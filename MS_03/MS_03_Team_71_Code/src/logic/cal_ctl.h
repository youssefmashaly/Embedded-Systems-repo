/*
 * cal_ctl.h - guided calibration mode (PURE LOGIC, host-tested). Runs INSIDE the MotorSafetyMotion task,
 * which stays the only owner of GP16/GP17: this module only returns (duty, GP17 level) for the task to apply.
 *
 * This is the ONE place where the motor may turn without a valid calibration. That is required to measure
 * it, and it is fenced in:
 *   - only after "cal start", which needs: no fault latched, motor parked, game idle, gates closed,
 *     fresh sonar, and limits LOW (or one HIGH with a KNOWN direction mapping, so we can leave it);
 *   - duty CAL_JOG_DUTY_PCT only; every drive is bounded in time (jog pulse <= CAL_JOG_PULSE_MS, renewed
 *     only by new commands = dead-man; findends steps of CAL_FIND_STEP_MS with pauses and hard timeouts);
 *   - ANY limit switch going HIGH stops on the same tick (except the one we are deliberately leaving,
 *     which must release within LIMIT_RELEASE_MAX_MS of driving); both limits HIGH = stop + fault (latched
 *     by motion_safety); stale or invalid sonar while driving = stop;
 *   - a GP17 change always waits MOTOR_REVERSE_DEADTIME_MS with PWM 0 (also right after "cal start");
 *   - "cal abort", a STOP notification or any latched fault stop the motor at once.
 * Commands: cal start | jog left | jog right | mark home|c1|c2|c3 | findends | save | clear | abort |
 *           note <text> | tol <cm>   (help/status are answered by Diagnostics from the status snapshot).
 *
 * MG996R continuous-rotation servo (TEAM71_MOTOR_DRIVER = SERVO_CR), all refused in an MD10C build:
 *   servo neutral <us> / servo deadband <us>: the live trim. Only with no fault latched and the motor
 *     stopped, either in calibration mode (IDLE) or outside a game. Applied at once (the HAL takes it
 *     only while stopped); persisted only by 'cal start' ... 'cal save' (cal start copies it into the draft).
 *   servo test: bench only (variant discovery, neutral creep). Refused during a game, with a fault, with a
 *     limit HIGH or while calibration motion is busy. Enters the fenced mode if needed (needs neither sonar
 *     nor a calibration), then: neutral HOLD, +offset PULSE, neutral HOLD, -offset PULSE, neutral HOLD
 *     (SERVO_TEST_* in tuning.h; HOLD >= reversal dead-time). Any limit HIGH (any phase), STOP, abort, fault ends it
 *     at neutral on the same tick. Leaves the mode afterwards if it entered it.
 */
#ifndef CAL_CTL_H
#define CAL_CTL_H
#include <stdbool.h>
#include <stdint.h>
#include "calib.h"

typedef enum {
    CCMD_NONE = 0, CCMD_START, CCMD_JOG_LEFT, CCMD_JOG_RIGHT, CCMD_MARK, CCMD_FINDENDS, CCMD_SAVE,
    CCMD_CLEAR, CCMD_ABORT, CCMD_NOTE, CCMD_TOL, CCMD_SERVO_NEUTRAL, CCMD_SERVO_DEADBAND, CCMD_SERVO_TEST,
    CCMD_COUNT
} ccmd_kind_t;

typedef struct {
    uint8_t kind;                 /* ccmd_kind_t */
    uint8_t arg;                  /* CCMD_MARK: cal_mark_t */
    float   value;                /* CCMD_TOL: cm; CCMD_SERVO_NEUTRAL/DEADBAND: us */
    char    text[CAL_NOTE_LEN];   /* CCMD_NOTE */
} cal_cmd_t;

typedef enum {
    CC_OFF = 0, CC_IDLE, CC_DEADTIME, CC_JOG, CC_FIND_DRIVE, CC_FIND_PAUSE, CC_FIND_MEASURE,
    CC_FIND_BACKOFF, CC_MARK, CC_SERVO_TEST, CC_STATE_COUNT
} cc_state_t;

#define CC_REPLY_LEN 96
typedef struct { uint8_t ok; char text[CC_REPLY_LEN]; } cc_reply_t;

typedef struct {
    uint32_t now_ms;
    bool     raw_left, raw_right;           /* true = HIGH = pressed / open */
    bool     sonar_present, sonar_valid;
    float    sonar_cm;
    uint32_t sonar_seq, sonar_age_ms;
    bool     stop_now;                      /* STOP notification */
    bool     ms_ready;                      /* ms_can_enter_calibrating() */
    bool     motor_parked;                  /* PWM 0, not moving (for 'cal clear' outside the mode) */
    bool     fsm_idle;                      /* Supervisor: IDLE or HOMING, nothing in progress */
    bool     gates_closed;
    uint32_t faults;                        /* egFaults */
    bool     driver_md10c;                  /* MD10C build: servo commands refused */
    const cal_values_t *stored;             /* the active valid record, or NULL */
    bool     has_cmd;
    cal_cmd_t cmd;
} cc_inputs_t;

#define CC_MAX_REPLY 3
typedef struct {
    uint8_t duty;                           /* applied only while motion_safety is CALIBRATING */
    int8_t  level;                          /* GP17 level, -1 = off */
    bool    enter_cal, exit_cal;            /* switch motion_safety into / out of CALIBRATING */
    bool    want_save;                      /* task: encode cc->draft, write, verify, then cc_store_done() */
    bool    want_clear;                     /* task: erase the record, then cc_store_done() */
    char    stop_cause;                     /* 'L'/'R': a limit stopped calibration motion this tick */
    uint16_t servo_neutral_us, servo_deadband_us;   /* live servo trim (every tick) */
    uint8_t n_reply;
    cc_reply_t reply[CC_MAX_REPLY];
} cc_outputs_t;

typedef struct {
    cc_state_t st, after_deadtime;
    uint32_t since;
    cal_values_t draft;
    bool     map_known;                     /* GP17 -> direction mapping known (record or findends) */
    uint8_t  map_right_level;
    /* drive */
    int8_t   level, pending_level, last_level;   /* last_level -2 = unknown (forces a dead-time) */
    uint8_t  duty;
    uint32_t drive_end, cont_start, stop_ms, drive_ms_departing, last_tick;
    char     depart;                        /* side we are leaving ('L'/'R'), 0 = none */
    bool     depart_released;
    /* sonar */
    uint32_t last_seq, last_valid_ms;
    float    last_cm;
    bool     have_cm, latest_valid;
    /* sampling (mark / end measure) */
    uint8_t  n_samp, mark_target;
    float    s_min, s_max, s_sum;
    uint32_t samp_start;
    /* findends */
    uint8_t  leg;                           /* 0 = A, 1 = B */
    int8_t   level_a;
    char     side_a, side_b;
    float    end_a, end_b, start_cm, step_ref;
    uint32_t leg_start;
    uint8_t  stall;
    /* MG996R servo trim (live) and servo test */
    uint16_t neutral_us, deadband_us;
    bool     trim_loaded;                   /* taken from the stored record on the first tick */
    uint8_t  test_phase;
    bool     test_entered;                  /* the test entered the mode: leave it afterwards */
    /* counters */
    uint32_t jog_cmds, aborts, limit_stops, sonar_stops;
} cc_t;

void cc_init(cc_t *c);
void cc_step(cc_t *c, const cc_inputs_t *in, cc_outputs_t *out);
/* The motor task reports the flash result of want_save / want_clear (same tick). */
void cc_store_done(cc_t *c, bool was_save, bool ok, const char *why, uint32_t now_ms, cc_outputs_t *out);
/* motion_safety left CALIBRATING (fault): stop and leave the mode. */
void cc_force_off(cc_t *c, uint32_t now_ms, const char *why, cc_outputs_t *out);
bool cc_active(const cc_t *c);
bool cc_moving(const cc_t *c);
const char *cc_state_name(cc_state_t s);

#endif
