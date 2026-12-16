#include "auto_rail.h"
#include "tuning.h"
#include "rtos_config.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

/* C1->HOME extra minus HOME->C1 extra (bench: 2500 - 2000). */
#define C1_BACK_DELTA (AUTO_RAIL_TIMED_C1_HOME_EXTRA_ON_MS - AUTO_RAIL_TIMED_HOME_C1_EXTRA_ON_MS)
static int32_t route_extra(uint8_t from, uint8_t to)
{
    static const int32_t e[4][4] = {
        {0, 0, 0, AUTO_RAIL_TIMED_HOME_C3_ROUTE_EXTRA_ON_MS},
        {0, 0, AUTO_RAIL_TIMED_C1_C2_EXTRA_ON_MS, AUTO_RAIL_TIMED_C1_C3_EXTRA_ON_MS},
        {0, AUTO_RAIL_TIMED_C2_C1_EXTRA_ON_MS, 0, AUTO_RAIL_TIMED_C2_C3_EXTRA_ON_MS},
        {0, AUTO_RAIL_TIMED_C3_C1_EXTRA_ON_MS, AUTO_RAIL_TIMED_C3_C2_EXTRA_ON_MS, 0}};
    return e[from][to];
}
static ar_input_t ready(void)
{
    ar_input_t i = {0};
    i.sonar_valid = i.home_installed = i.link_up = i.direction_verified = true;
    i.end_verified = i.targets_verified = i.coast_verified = true;
    i.near_verified = i.actuator_safe = i.other_motor_idle = true;
    i.sonar_cm = 5.0f; i.sonar_seq = 1;
    return i;
}
static void tick(auto_rail_t *r, ar_input_t *i, ar_output_t *o, uint32_t ms, float cm)
{ i->now_ms = ms; i->sonar_cm = cm; i->sonar_seq++; auto_rail_step(r, i, o); }
static void fixture_init(auto_rail_t *r)
{
    auto_rail_init(r); r->home_witnessed = true; r->home_ref_cm = HOME_SONAR_CM;
    /* Host-only measured profiles: production starts with all four invalid. */
    for (unsigned level = 0; level < 2; ++level) {
        r->speed_cal[level][0] = (ar_speed_cal_t){true, 20u, 2.0f, 0.05f, 1u};
        r->speed_cal[level][1] = (ar_speed_cal_t){true, 25u, 2.5f, 0.05f, 2u};
    }
}
static uint32_t sequence_arrive(auto_rail_t *r, ar_input_t *i, ar_output_t *o,
                                uint32_t t, float from, float destination)
{
    i->cmd = AR_CMD_NONE;
    tick(r, i, o, t + 5, from);
    tick(r, i, o, t + 400, from); /* also covers safe direction-change dead time */
    tick(r, i, o, t + 600, destination);
    assert(r->phase == AR_STOPPING && o->duty == 0);
    tick(r, i, o, t + 800, destination);
    tick(r, i, o, t + 820, destination);
    tick(r, i, o, t + 840, destination);
    tick(r, i, o, t + 860, destination);
    assert(r->phase == AR_PAUSE && o->duty == 0);
    return t + 860;
}
static uint32_t subsystem_arrive(auto_rail_t *r, ar_input_t *i, ar_output_t *o,
                                 uint32_t t, float from, float destination, uint8_t col)
{
    i->cmd = AR_CMD_NONE;
    tick(r, i, o, t + 5, from);
    tick(r, i, o, t + 400, from);
    tick(r, i, o, t + 600, destination);
    assert(r->phase == AR_STOPPING && o->duty == 0);
    tick(r, i, o, t + 800, destination);
    tick(r, i, o, t + 820, destination);
    tick(r, i, o, t + 840, destination);
    tick(r, i, o, t + 860, destination);
    assert(r->phase == AR_DROP_WAIT && o->drop_request && o->drop_column == col);
    assert(i->bench_counts[col - 1] < 3); /* arrival did not increment count */
    i->drop_seq++; i->drop_ok = true; i->bench_counts[col - 1]++;
    tick(r, i, o, t + 6500, destination);
    assert(r->phase == AR_PAUSE && o->duty == 0);
    return t + 6500;
}
static void run_until_done(auto_rail_t *r, ar_input_t *i, ar_output_t *o, uint32_t limit_ms)
{
    i->cmd = AR_CMD_NONE;
    const uint32_t s = i->now_ms;
    while (r->phase != AR_TIMED_DONE && i->now_ms - s < limit_ms) {
        i->now_ms += 5u; auto_rail_step(r, i, o);
        assert(r->phase != AR_FAULT);
        if (o->duty) assert(o->dir_level == (int8_t)r->planned_dir_level && o->duty <= r->planned_duty_pct);
        auto_rail_record_output(r, i->now_ms, o->duty);
    }
    assert(r->phase == AR_TIMED_DONE && o->duty == 0 &&
           r->move_motor_on_ms >= r->planned_motor_on_ms &&
           r->move_motor_on_ms <= r->planned_motor_on_ms + 10u);
}
/* Player game (web PLAY tab): Pico-owned counts, player-timed drops, 9/9 -> 5 s -> HOME. */
static void game_step(auto_rail_t *g, ar_input_t *gi, ar_output_t *o, ar_cmd_t cmd, uint32_t dt)
{ gi->cmd = cmd; gi->now_ms += dt; auto_rail_step(g, gi, o); }
static void game_drop_ok(auto_rail_t *g, ar_input_t *gi, ar_output_t *o, uint8_t col)
{
    game_step(g, gi, o, AR_CMD_GAME_DROP, 5u);
    assert(g->phase == AR_DROP_WAIT && o->drop_request && o->game_drop && o->drop_column == col &&
           o->duty == 0 && !strcmp(g->game_reason, "GAME_DROP_STARTED"));
    /* A second tap while GP15 cycles is ignored: it never stops or re-requests. */
    game_step(g, gi, o, AR_CMD_GAME_DROP, 5u);
    assert(g->phase == AR_DROP_WAIT && !o->drop_request && !o->drop_cancel &&
           !strcmp(g->game_reason, "RAIL_BUSY_WAIT"));
    game_step(g, gi, o, AR_CMD_NONE, 3000u);
    assert(g->phase == AR_DROP_WAIT && o->duty == 0);
    gi->drop_seq++; gi->drop_ok = true;
    game_step(g, gi, o, AR_CMD_NONE, 3000u);
    assert(g->manual_reference_valid && g->manual_reference_column == col && o->duty == 0);
}
static void game_tests(void)
{
    auto_rail_t g; ar_output_t o; ar_input_t gi = ready();
    fixture_init(&g);
    gi.now_ms = 1000u;
    game_step(&g, &gi, &o, AR_CMD_GAME_START, 0u);
    assert(!g.game_active && g.game_seq == 1u &&
           !strcmp(g.game_reason, "GAME_START_REQUIRES_CONFIRMED_POSITION_USE_ADMIN"));
    game_step(&g, &gi, &o, AR_CMD_MANUAL_HOME, 5u);
    game_step(&g, &gi, &o, AR_CMD_GAME_DROP, 5u);
    assert(!strcmp(g.game_reason, "GAME_NOT_ACTIVE") && !o.drop_request);
    gi.external_fault = true;
    game_step(&g, &gi, &o, AR_CMD_GAME_START, 5u);
    assert(!g.game_active && !strcmp(g.game_reason, "GAME_START_SAFETY_INTERLOCK"));
    gi.external_fault = false;
    game_step(&g, &gi, &o, AR_CMD_GAME_START, 5u);
    assert(g.game_active && !strcmp(g.game_state, "PLAYING") && !strcmp(g.game_reason, "GAME_STARTED") &&
           g.game_counts[0] == 0 && g.game_counts[1] == 0 && g.game_counts[2] == 0 && o.duty == 0);
    game_step(&g, &gi, &o, AR_CMD_GAME_START, 5u);
    assert(!strcmp(g.game_reason, "GAME_ALREADY_ACTIVE") && g.game_active);
    game_step(&g, &gi, &o, AR_CMD_GAME_DROP, 5u);          /* never drop at HOME */
    assert(!strcmp(g.game_reason, "GAME_DROP_REQUIRES_CARRIAGE_AT_A_COLUMN") &&
           !o.drop_request && g.phase != AR_DROP_WAIT);

    static const uint8_t order[3] = {2u, 1u, 3u};
    for (unsigned k = 0; k < 3u; ++k) {
        const uint8_t col = order[k];
        game_step(&g, &gi, &o, (ar_cmd_t)(AR_CMD_C1 + col - 1u), 5u);
        assert(g.phase == AR_TIMED_DEADTIME && g.column == col);
        run_until_done(&g, &gi, &o, 40000u);
        /* The player may think for minutes: no 60 s lease during a game. */
        game_step(&g, &gi, &o, AR_CMD_NONE, AUTO_RAIL_MANUAL_REFERENCE_LEASE_MS + 30000u);
        for (unsigned d = 0; d < 3u; ++d) {
            game_drop_ok(&g, &gi, &o, col);
            assert(g.game_counts[col - 1u] == d + 1u);
            if (k < 2u || d < 2u)
                assert(g.phase == AR_IDLE && !strcmp(g.game_reason, "GAME_DROP_DONE") && !g.game_home_pending);
        }
        if (k < 2u) {
            game_step(&g, &gi, &o, AR_CMD_GAME_DROP, 5u);
            assert(!strcmp(g.game_reason, "GAME_COLUMN_FULL_CHOOSE_ANOTHER") && !o.drop_request &&
                   g.phase == AR_IDLE);
        }
        if (k == 1u) {                                     /* back to the full C2: refused, no motor */
            game_step(&g, &gi, &o, AR_CMD_C2, 5u);
            assert(g.phase == AR_REFUSED && o.duty == 0 && g.manual_reference_valid &&
                   !strcmp(g.reason, "GAME_COLUMN_FULL_CHOOSE_ANOTHER"));
        }
    }
    /* 9/9: warning countdown, then exactly one timed RIGHT run HOME. */
    assert(g.phase == AR_IDLE && g.game_home_pending && g.game_active &&
           !strcmp(g.game_state, "HOMING_COUNTDOWN") && !strcmp(g.game_reason, "GAME_COMPLETE_RAIL_HOMING_SOON"));
    const uint32_t done_at = gi.now_ms;
    ar_timed_plan_t home;
    assert(!auto_rail_timed_plan(&g, 0u, &home) && home.dir_level == MOTOR_DIR_LEVEL_RIGHT);
    game_step(&g, &gi, &o, AR_CMD_C1, 5u);                  /* nothing else may start meanwhile */
    assert(g.phase == AR_REFUSED && o.duty == 0 && g.game_home_pending &&
           !strcmp(g.reason, "GAME_AUTO_HOME_COUNTDOWN_WAIT"));
    while (gi.now_ms - done_at < AUTO_RAIL_GAME_HOME_DELAY_MS - 10u) {
        game_step(&g, &gi, &o, AR_CMD_NONE, 5u);
        assert(o.duty == 0 && g.game_home_pending && !auto_rail_busy(g.phase));
    }
    while (g.game_home_pending) game_step(&g, &gi, &o, AR_CMD_NONE, 5u);
    assert(gi.now_ms - done_at >= AUTO_RAIL_GAME_HOME_DELAY_MS &&
           gi.now_ms - done_at <= AUTO_RAIL_GAME_HOME_DELAY_MS + 5u);
    assert(g.phase == AR_TIMED_DEADTIME && g.column == 0u && g.game_homing &&
           g.planned_dir_level == MOTOR_DIR_LEVEL_RIGHT && g.planned_motor_on_ms == home.total_ms &&
           !strcmp(g.game_state, "RETURNING_HOME"));
    run_until_done(&g, &gi, &o, 40000u);
    assert(!g.game_active && !g.game_homing && !strcmp(g.game_state, "COMPLETE_HOME_ESTIMATED") &&
           g.manual_reference_column == 0u && g.game_counts[0] == 3 && g.game_counts[1] == 3 &&
           g.game_counts[2] == 3);

    /* STOP while the gate cycles: cancel the drop, end the game, forget the position. */
    game_step(&g, &gi, &o, AR_CMD_GAME_START, 5u);
    assert(g.game_active && g.game_counts[2] == 0);
    game_step(&g, &gi, &o, AR_CMD_C1, 5u);
    run_until_done(&g, &gi, &o, 40000u);
    game_step(&g, &gi, &o, AR_CMD_GAME_DROP, 5u);
    assert(g.phase == AR_DROP_WAIT && o.game_drop);
    game_step(&g, &gi, &o, AR_CMD_STOP, 5u);
    assert(g.phase == AR_STOPPED && o.drop_cancel && !g.game_active && !g.game_drop &&
           !g.manual_reference_valid && !strcmp(g.game_state, "ABORTED_STOPPED"));

    /* A refused GP15 cycle keeps the position and the count; GP18 at rest ends the game. */
    game_step(&g, &gi, &o, AR_CMD_MANUAL_HOME, 5u);
    game_step(&g, &gi, &o, AR_CMD_GAME_START, 5u);
    game_step(&g, &gi, &o, AR_CMD_C1, 5u);
    run_until_done(&g, &gi, &o, 40000u);
    game_step(&g, &gi, &o, AR_CMD_GAME_DROP, 5u);
    gi.drop_seq++; gi.drop_ok = false;
    game_step(&g, &gi, &o, AR_CMD_NONE, 500u);
    assert(g.phase == AR_REFUSED && g.manual_reference_valid && g.game_active &&
           g.game_counts[0] == 0 && !strcmp(g.game_reason, "GAME_DROP_REFUSED_OR_ABORTED"));
    gi.gp18_high = true;
    game_step(&g, &gi, &o, AR_CMD_NONE, 5u);
    assert(g.phase == AR_FAULT && o.fault && !g.game_active && g.gp18_return_pending &&
           !strcmp(g.game_state, "ABORTED_FAULT"));
    gi.gp18_high = false;

    /* GAME END during the countdown cancels the automatic HOME run. */
    auto_rail_t e; fixture_init(&e);
    ar_input_t ei = ready(); ei.now_ms = 1000u;
    game_step(&e, &ei, &o, AR_CMD_MANUAL_C1, 0u);
    game_step(&e, &ei, &o, AR_CMD_GAME_START, 5u);
    e.game_counts[0] = 2u; e.game_counts[1] = e.game_counts[2] = 3u;   /* eight already in */
    game_drop_ok(&e, &ei, &o, 1u);
    assert(e.game_home_pending);
    game_step(&e, &ei, &o, AR_CMD_GAME_END, 5u);
    assert(!e.game_home_pending && !e.game_active && !strcmp(e.game_state, "ENDED_BY_OPERATOR"));
    game_step(&e, &ei, &o, AR_CMD_NONE, AUTO_RAIL_GAME_HOME_DELAY_MS + 100u);
    assert(!auto_rail_busy(e.phase) && o.duty == 0);
    puts("player game: counts, drop timing, column full, 9/9 -> 5 s -> HOME, STOP/GP18 abort PASS");
}
int main(void)
{
    auto_rail_t r; ar_output_t o; ar_input_t i = ready();
    /* Manually placed HOME authorizes one timed LEFT C2 trial. Neither HOME
     * nor arrival is falsely declared to have a sonar witness. */
    auto_rail_t timed;
    auto_rail_init(&timed);
    ar_input_t ti = ready();
    ti.sonar_valid = false; ti.sonar_cm = NAN;
    ti.end_verified = ti.targets_verified = ti.coast_verified = false;
    ti.cmd = AR_CMD_MANUAL_HOME;
    auto_rail_step(&timed, &ti, &o);
    assert(timed.manual_home_confirmed && !timed.home_witnessed && timed.phase == AR_IDLE);
    ti.cmd = AR_CMD_ARM;
    auto_rail_step(&timed, &ti, &o);
    assert(timed.phase == AR_ARMED && timed.timed_only);
    timed.speed_cal[MOTOR_DIR_LEVEL_SONAR_INCREASE][1] =
        (ar_speed_cal_t){true, 35u, 2.02f / 1.505f, 0.02f, 1u};
    ti.cmd = AR_CMD_C2;
    auto_rail_step(&timed, &ti, &o);
    assert(timed.phase == AR_TIMED_DEADTIME);
    assert(timed.planned_dir_level == 0 && timed.planned_travel_cm > 7.59f);
    assert(timed.planned_cruise_ms > 5500 && timed.planned_cruise_ms < 6000);
    assert(timed.planned_adjustment_ms == 5000u);
    assert(timed.planned_motor_on_ms == timed.planned_cruise_ms + 5000u);
    ti.cmd = AR_CMD_NONE;
    uint8_t peak_duty = 0;
    bool ran_past_base = false;
    for (uint32_t ms = 5; ms < 12000 && timed.phase != AR_TIMED_DONE; ms += 5) {
        ti.now_ms = ms;
        auto_rail_step(&timed, &ti, &o);
        if (timed.move_motor_on_ms >= timed.planned_cruise_ms &&
            timed.move_motor_on_ms < timed.planned_motor_on_ms) {
            assert(timed.phase == AR_TIMED_MOVING && o.duty > 0);
            ran_past_base = true;
        }
        if (o.duty) assert(o.dir_level == 0 && o.duty <= 35);
        if (o.duty > peak_duty) peak_duty = o.duty;
        auto_rail_record_output(&timed, ms, o.duty);
    }
    assert(ran_past_base && timed.phase == AR_TIMED_DONE && o.duty == 0 && peak_duty == 35);
    assert(timed.move_motor_on_ms >= timed.planned_motor_on_ms);
    assert(!strcmp(timed.terminal_reason, "TIMED_RUN_COMPLETE_POSITION_UNVERIFIED"));
    /* The completed run leaves a TRACKED (time-estimated) C2 position, not a witness. */
    assert(!timed.manual_home_confirmed && timed.manual_reference_valid &&
           timed.position_tracked && timed.manual_reference_column == 2u &&
           !timed.timed_only && !timed.drop_pending);
    assert(timed.reverse_c2_ready && timed.last_home_c2_on_ms == timed.move_motor_on_ms);
    ti.cmd = AR_CMD_REVERSE_C2;
    auto_rail_step(&timed, &ti, &o);
    assert(timed.phase == AR_REFUSED && !strcmp(timed.reason,
           "RIGHT_ROUTE_REQUIRES_INDEPENDENT_HOME_END_CUTOFF"));
    ti.end_verified = true;
    timed.speed_cal[1][1] = (ar_speed_cal_t){true, 35, 1.0f, 0.02f, 1};
    auto_rail_step(&timed, &ti, &o);
    assert(timed.phase == AR_REFUSED && !strcmp(timed.reason,
           "REVERSE_C2_EQUAL_TIME_EXCEEDS_RIGHT_WATCHDOG"));
    /* A refusal does not grant a new physical C2 reference or auto-retry. */
    ti.end_verified = false;

    /* Operator-confirmed C2 -> RETURN HOME mirrors the HOME->C2 plan exactly:
     * GP17=1, saved LEFT duty, same base + 5000 ms, 16 s bound, 17 s wall.
     * No RIGHT profile and no HOME-end cutoff flag are required for this route only. */
    {
        const ar_speed_cal_t left = {true, 35u, 0.75f, 0.02f, 1u}; /* ~15.1 s plan */
        auto_rail_t out; auto_rail_init(&out);
        ar_input_t oi = ready();
        oi.sonar_valid = false; oi.sonar_cm = NAN;
        oi.end_verified = oi.targets_verified = oi.coast_verified = false;
        out.speed_cal[0][1] = left;
        oi.cmd = AR_CMD_MANUAL_HOME; auto_rail_step(&out, &oi, &o);
        oi.cmd = AR_CMD_C2; auto_rail_step(&out, &oi, &o);
        assert(out.phase == AR_TIMED_DEADTIME && out.planned_on_limit_ms == 16000u);
        const uint32_t outbound_plan = out.planned_motor_on_ms;
        assert(outbound_plan > 15000u && outbound_plan <= 16000u);

        auto_rail_t m; auto_rail_init(&m);
        ar_input_t mi = ready();
        mi.sonar_valid = false; mi.sonar_cm = NAN;
        mi.end_verified = mi.targets_verified = mi.coast_verified = false;
        m.speed_cal[0][1] = left;              /* RIGHT profile deliberately missing */
        /* C1 -> HOME: same base as HOME -> C1, + its own (bench-tuned) extra. */
        auto_rail_t c1out; auto_rail_init(&c1out);
        c1out.speed_cal[0][1] = left;
        oi.cmd = AR_CMD_MANUAL_HOME; auto_rail_step(&c1out, &oi, &o);
        oi.cmd = AR_CMD_C1; auto_rail_step(&c1out, &oi, &o);
        assert(c1out.phase == AR_TIMED_DEADTIME && c1out.planned_adjustment_ms == 2000u);
        mi.cmd = AR_CMD_MANUAL_C1; auto_rail_step(&m, &mi, &o);
        mi.cmd = AR_CMD_HOME; auto_rail_step(&m, &mi, &o);
        assert(m.phase == AR_TIMED_DEADTIME && m.column == 0u && m.planned_dir_level == 1u &&
               m.planned_duty_pct == 35u && m.planned_adjustment_ms == 2500 &&
               m.planned_motor_on_ms == c1out.planned_motor_on_ms + C1_BACK_DELTA &&
               m.planned_on_limit_ms == 15000u && m.planned_wall_ms == 17000u &&
               !strcmp(m.reason, "C1_HOME_MIRROR_TIMED_MOVE_STARTED_POSITION_UNVERIFIED"));
        {
            const uint32_t s0 = mi.now_ms; uint8_t pk = 0;
            mi.cmd = AR_CMD_NONE;
            for (uint32_t ms = s0 + 5u; ms < s0 + 10000u && m.phase != AR_TIMED_DONE; ms += 5u) {
                mi.now_ms = ms; auto_rail_step(&m, &mi, &o);
                assert(m.phase != AR_FAULT);
                if (o.duty) assert(o.dir_level == 1 && o.duty <= 35u);
                if (o.duty > pk) pk = o.duty;
                auto_rail_record_output(&m, ms, o.duty);
            }
            assert(m.phase == AR_TIMED_DONE && o.duty == 0 && pk == 35u &&
                   m.move_motor_on_ms >= c1out.planned_motor_on_ms + C1_BACK_DELTA &&
                   m.move_motor_on_ms <= c1out.planned_motor_on_ms + C1_BACK_DELTA + 10u);
        }
        /* C2->C1 is now open: RIGHT for (C2->HOME time) - (C1->HOME time). */
        mi.cmd = AR_CMD_MANUAL_C2; auto_rail_step(&m, &mi, &o);
        mi.cmd = AR_CMD_C1; auto_rail_step(&m, &mi, &o);
        assert(m.phase == AR_TIMED_DEADTIME && m.planned_dir_level == 1u && m.column == 1u &&
               m.planned_motor_on_ms == outbound_plan - (c1out.planned_motor_on_ms + C1_BACK_DELTA) &&
               m.planned_adjustment_ms == AUTO_RAIL_TIMED_C2_C1_EXTRA_ON_MS &&
               !strcmp(m.reason, "TIMED_MOVE_STARTED_POSITION_UNVERIFIED"));
        mi.cmd = AR_CMD_STOP; auto_rail_step(&m, &mi, &o);
        assert(m.phase == AR_STOPPED && !m.manual_reference_valid);
        mi.cmd = AR_CMD_MANUAL_C2; auto_rail_step(&m, &mi, &o);
        mi.cmd = AR_CMD_HOME; auto_rail_step(&m, &mi, &o);
        assert(m.phase == AR_TIMED_DEADTIME && m.column == 0u && m.planned_dir_level == 1u &&
               m.planned_duty_pct == 35u && m.planned_adjustment_ms == 5000u &&
               m.planned_motor_on_ms == outbound_plan && m.planned_on_limit_ms == 16000u &&
               m.planned_wall_ms == 17000u && !strcmp(m.reason,
               "C2_HOME_MIRROR_TIMED_MOVE_STARTED_POSITION_UNVERIFIED"));
        mi.cmd = AR_CMD_NONE;
        uint8_t peak = 0;
        const uint32_t t0 = mi.now_ms;
        for (uint32_t ms = t0 + 5u; ms < t0 + 20000u && m.phase != AR_TIMED_DONE; ms += 5u) {
            mi.now_ms = ms;
            auto_rail_step(&m, &mi, &o);
            assert(m.phase != AR_FAULT);
            if (o.duty) assert(o.dir_level == 1 && o.duty <= 35u);
            if (o.duty > peak) peak = o.duty;
            auto_rail_record_output(&m, ms, o.duty);
        }
        assert(m.phase == AR_TIMED_DONE && o.duty == 0 && peak == 35u);
        assert(mi.now_ms - t0 < 17000u);
        /* PWM-off lands on the tick after the plan is reached: at most two 5 ms ticks over. */
        assert(m.move_motor_on_ms >= outbound_plan && m.move_motor_on_ms <= outbound_plan + 10u);
        assert(!strcmp(m.terminal_reason, "TIMED_RUN_COMPLETE_POSITION_UNVERIFIED"));
        assert(m.manual_reference_valid && m.position_tracked && m.manual_reference_column == 0u &&
               !m.reverse_c2_ready && !m.drop_pending);

        /* STOP during the mirrored run cuts PWM immediately and needs a new reference. */
        mi.cmd = AR_CMD_MANUAL_C2; auto_rail_step(&m, &mi, &o);
        mi.cmd = AR_CMD_HOME; auto_rail_step(&m, &mi, &o);
        mi.cmd = AR_CMD_NONE;
        for (unsigned k = 0; k < 200; ++k) {
            mi.now_ms += 5u; auto_rail_step(&m, &mi, &o);
            auto_rail_record_output(&m, mi.now_ms, o.duty);
        }
        assert(m.phase == AR_TIMED_MOVING && o.duty > 0);
        mi.cmd = AR_CMD_STOP; mi.now_ms += 5u; auto_rail_step(&m, &mi, &o);
        assert(m.phase == AR_STOPPED && o.duty == 0 && !m.manual_reference_valid);
        /* GP18 or link loss during the mirrored run is a fault with PWM off. */
        mi.cmd = AR_CMD_MANUAL_C2; mi.now_ms += 5u; auto_rail_step(&m, &mi, &o);
        mi.cmd = AR_CMD_HOME; auto_rail_step(&m, &mi, &o);
        mi.cmd = AR_CMD_NONE;
        for (unsigned k = 0; k < 200; ++k) { mi.now_ms += 5u; auto_rail_step(&m, &mi, &o); }
        mi.link_up = false; mi.now_ms += 5u; auto_rail_step(&m, &mi, &o);
        assert(m.phase == AR_FAULT && o.duty == 0 && !strcmp(m.reason, "LINK_LOST") &&
               !m.manual_reference_valid && !m.gp18_return_pending);
    }

    /* HOME->C3: straight-line extension of the confirmed HOME->C1 / HOME->C2 plans
     * (C1 2.90, C2 9.90, C3 16.20 cm); C3->HOME reverses it for the same time.
     * No targets/coast/HOME-end flags needed; 32 s bound, 34 s wall. */
    {
        const ar_speed_cal_t left = {true, 35u, 0.75f, 0.02f, 1u};
        uint32_t t1, t2;
        {
            auto_rail_t p; auto_rail_init(&p); p.speed_cal[0][1] = left;
            ar_input_t pi = ready(); pi.sonar_valid = false; pi.sonar_cm = NAN;
            pi.end_verified = pi.targets_verified = pi.coast_verified = false;
            pi.cmd = AR_CMD_MANUAL_HOME; auto_rail_step(&p, &pi, &o);
            pi.cmd = AR_CMD_C1; auto_rail_step(&p, &pi, &o); t1 = p.planned_motor_on_ms;
            auto_rail_init(&p); p.speed_cal[0][1] = left;
            pi.cmd = AR_CMD_MANUAL_HOME; auto_rail_step(&p, &pi, &o);
            pi.cmd = AR_CMD_C2; auto_rail_step(&p, &pi, &o); t2 = p.planned_motor_on_ms;
        }
        const uint32_t c3_plan = t2 + (uint32_t)ceilf((float)(t2 - t1) *
            (COLUMN3_SONAR_CM - COLUMN2_SONAR_CM) / (COLUMN2_SONAR_CM - COLUMN1_SONAR_CM));
        assert(c3_plan > 26000u && c3_plan < 26500u);   /* ~26.2 s at the 0.75 cm/s record */

        auto_rail_t c3; auto_rail_init(&c3); c3.speed_cal[0][1] = left;
        ar_input_t ci = ready(); ci.sonar_valid = false; ci.sonar_cm = NAN;
        ci.end_verified = ci.targets_verified = ci.coast_verified = false;
        ci.cmd = AR_CMD_MANUAL_HOME; auto_rail_step(&c3, &ci, &o);
        ci.cmd = AR_CMD_C3; auto_rail_step(&c3, &ci, &o);
        assert(c3.phase == AR_TIMED_DEADTIME && c3.column == 3u && c3.planned_dir_level == 0u &&
               c3.planned_duty_pct == 35u && c3.planned_motor_on_ms == c3_plan +
               AUTO_RAIL_TIMED_HOME_C3_EXTRA_ON_MS + AUTO_RAIL_TIMED_HOME_C3_ROUTE_EXTRA_ON_MS &&
               AUTO_RAIL_TIMED_HOME_C3_ROUTE_EXTRA_ON_MS == 500 && c3.planned_adjustment_ms == 3500 &&
               c3.planned_on_limit_ms == AUTO_RAIL_TIMED_C3_MAX_ON_MS &&
               c3.planned_wall_ms == AUTO_RAIL_TIMED_C3_MOVE_TIMEOUT_MS &&
               !strcmp(c3.reason, "HOME_C3_TIMED_MOVE_STARTED_POSITION_UNVERIFIED"));
        const uint32_t s0 = ci.now_ms; ci.cmd = AR_CMD_NONE;
        for (uint32_t ms = s0 + 5u; ms < s0 + 40000u && c3.phase != AR_TIMED_DONE; ms += 5u) {
            ci.now_ms = ms; auto_rail_step(&c3, &ci, &o);
            assert(c3.phase != AR_FAULT);
            if (o.duty) assert(o.dir_level == 0 && o.duty <= 35u);
            auto_rail_record_output(&c3, ms, o.duty);
        }
        assert(c3.phase == AR_TIMED_DONE && o.duty == 0 && ci.now_ms - s0 < 32000u &&
               c3.move_motor_on_ms >= c3.planned_motor_on_ms &&
               c3.move_motor_on_ms <= c3.planned_motor_on_ms + 10u && !c3.drop_pending);
        /* The completed run leaves a tracked C3: the return needs no new confirmation. */
        assert(c3.manual_reference_valid && c3.position_tracked && c3.manual_reference_column == 3u &&
               !strcmp(auto_rail_position_label(&c3), "C3"));

        /* C3 -> RETURN HOME: GP17=1, saved LEFT duty, base + 3000 ms (= HOME->C3 total). */
        ci.cmd = AR_CMD_HOME; auto_rail_step(&c3, &ci, &o);
        assert(c3.phase == AR_TIMED_DEADTIME && c3.column == 0u && c3.planned_dir_level == 1u &&
               c3.planned_duty_pct == 35u &&
               c3.planned_motor_on_ms == c3_plan + AUTO_RAIL_TIMED_C3_HOME_EXTRA_ON_MS &&
               c3.planned_adjustment_ms == AUTO_RAIL_TIMED_C3_HOME_EXTRA_ON_MS &&
               c3.planned_on_limit_ms == AUTO_RAIL_TIMED_C3_MAX_ON_MS &&
               !strcmp(c3.reason, "C3_HOME_TIMED_MOVE_STARTED_POSITION_UNVERIFIED"));
        run_until_done(&c3, &ci, &o, 40000u);
        assert(c3.manual_reference_valid && c3.manual_reference_column == 0u);

        /* Any order, chained from tracked positions with no re-confirmation:
         * LEFT = T[dst] - T[src], RIGHT = R[src] - R[dst] (confirmed totals). */
        const uint32_t T[4] = {0u, t1, t2, c3_plan + AUTO_RAIL_TIMED_HOME_C3_EXTRA_ON_MS};
        const uint32_t R[4] = {0u, t1 - AUTO_RAIL_TIMED_HOME_C1_EXTRA_ON_MS + AUTO_RAIL_TIMED_C1_HOME_EXTRA_ON_MS,
                               t2, c3_plan + AUTO_RAIL_TIMED_C3_HOME_EXTRA_ON_MS};
        static const uint8_t route[] = {1u, 2u, 3u, 1u, 3u, 2u, 1u, 0u, 2u, 0u};
        static const ar_cmd_t cmd_of[4] = {AR_CMD_HOME, AR_CMD_C1, AR_CMD_C2, AR_CMD_C3};
        uint8_t at = 0u;
        for (unsigned k = 0; k < sizeof route; ++k) {
            const uint8_t to = route[k];
            ci.cmd = cmd_of[to]; auto_rail_step(&c3, &ci, &o);
            const uint32_t want = (uint32_t)((int32_t)(T[to] > T[at] ? T[to] - T[at] : R[at] - R[to]) +
                                             route_extra(at, to));
            assert(c3.phase == AR_TIMED_DEADTIME && c3.column == to &&
                   c3.planned_dir_level == (T[to] > T[at] ? 0u : 1u) &&
                   c3.planned_motor_on_ms == want && c3.planned_duty_pct == 35u);
            run_until_done(&c3, &ci, &o, 40000u);
            assert(c3.manual_reference_valid && c3.manual_reference_column == to);
            at = to;
        }
        ci.cmd = AR_CMD_HOME; auto_rail_step(&c3, &ci, &o);   /* already at HOME */
        assert(c3.phase == AR_REFUSED && !strcmp(c3.reason, "TIMED_TARGET_EQUALS_MANUAL_REFERENCE"));
        ci.cmd = AR_CMD_C1; auto_rail_step(&c3, &ci, &o);     /* a refusal keeps the position */
        assert(c3.phase == AR_TIMED_DEADTIME && c3.planned_motor_on_ms == T[1]);
        run_until_done(&c3, &ci, &o, 40000u);
        /* The tracked position expires like an operator reference. */
        ci.now_ms += AUTO_RAIL_MANUAL_REFERENCE_LEASE_MS + 1u;
        ci.cmd = AR_CMD_C2; auto_rail_step(&c3, &ci, &o);
        assert(c3.phase == AR_REFUSED && !c3.manual_reference_valid &&
               !strcmp(c3.reason, "MANUAL_REFERENCE_EXPIRED_RECONFIRM"));

        /* GP18 near the end of HOME->C3 = carriage on the switch: PWM off, fault latched,
         * then ONE automatic RIGHT return for the estimated time, switch still pressed. */
        ci.cmd = AR_CMD_MANUAL_HOME; auto_rail_step(&c3, &ci, &o);
        ci.cmd = AR_CMD_C3; auto_rail_step(&c3, &ci, &o);
        ci.cmd = AR_CMD_NONE;
        while (c3.move_motor_on_ms < T[3] - 500u) {
            ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o);
            auto_rail_record_output(&c3, ci.now_ms, o.duty);
        }
        ci.gp18_high = true; ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o);
        auto_rail_record_output(&c3, ci.now_ms, o.duty);
        assert(c3.phase == AR_FAULT && o.duty == 0 && o.fault &&
               !strcmp(c3.reason, "FAR_LIMIT_TRIGGERED") && !c3.manual_reference_valid);
        assert(c3.gp18_return_pending && !c3.gp18_need_release &&
               !strcmp(c3.gp18_trip_label, "C3") && !strcmp(c3.gp18_return_state, "PENDING") &&
               c3.gp18_trip_tau_ms >= T[3] - 500u && c3.gp18_trip_tau_ms <= T[3] - 490u &&
               c3.gp18_return_on_ms == c3.gp18_trip_tau_ms);   /* C2..C3: RIGHT == LEFT time */
        ci.external_fault = ci.recovery_fault_only = true;      /* only FAULT_LIMIT_RIGHT latched */
        const uint32_t trip_at = ci.now_ms;
        while (c3.phase == AR_FAULT) {
            ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o);
            assert(o.duty == 0 && ci.now_ms - trip_at <= AUTO_RAIL_GP18_RETURN_DELAY_MS + 5u);
        }
        assert(ci.now_ms - trip_at >= AUTO_RAIL_GP18_RETURN_DELAY_MS &&
               c3.phase == AR_TIMED_DEADTIME && c3.gp18_returning && c3.column == 0u &&
               c3.planned_dir_level == 1u && c3.planned_motor_on_ms == c3.gp18_return_on_ms &&
               !strcmp(c3.reason, "GP18_AUTO_RETURN_HOME_STARTED_POSITION_ESTIMATED"));
        {
            uint32_t s2 = ci.now_ms;
            while (c3.phase != AR_TIMED_DONE && ci.now_ms - s2 < 40000u) {
                if (c3.move_motor_on_ms >= 600u) ci.gp18_high = false;   /* carriage leaves the switch */
                ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o);
                assert(c3.phase != AR_FAULT);
                if (o.duty) assert(o.dir_level == 1 && o.duty <= 35u);
                auto_rail_record_output(&c3, ci.now_ms, o.duty);
            }
        }
        assert(c3.phase == AR_TIMED_DONE && o.duty == 0 &&
               c3.move_motor_on_ms >= c3.gp18_return_on_ms &&
               c3.move_motor_on_ms <= c3.gp18_return_on_ms + 10u &&
               !strcmp(c3.reason, "GP18_AUTO_RETURN_HOME_DONE_FAULT_STILL_LATCHED") &&
               !strcmp(c3.gp18_return_state, "DONE_HOME_ESTIMATED_FAULT_LATCHED") &&
               c3.manual_reference_valid && c3.manual_reference_column == 0u);
        ci.cmd = AR_CMD_C1; auto_rail_step(&c3, &ci, &o);  /* latched fault still blocks motion */
        assert(c3.phase == AR_REFUSED && !strcmp(c3.reason, "TIMED_MOVE_SAFETY_INTERLOCK"));
        ci.external_fault = ci.recovery_fault_only = false; /* operator cleared the fault */

        /* Bench-tuned routes (2026-12-16): C1->HOME 0.5 s shorter makes C2->C1 and
         * C3->C1 0.5 s longer through the model; C3->C2 has its own -0.5 s. */
        assert(R[2] - R[1] == (T[2] - T[1]) - C1_BACK_DELTA + AUTO_RAIL_TIMED_HOME_C2_EXTRA_ON_MS -
                              AUTO_RAIL_TIMED_C2_HOME_EXTRA_ON_MS);
        assert(AUTO_RAIL_TIMED_C3_C2_EXTRA_ON_MS == -500 && AUTO_RAIL_TIMED_C2_C1_EXTRA_ON_MS == 0 &&
               AUTO_RAIL_TIMED_C3_C1_EXTRA_ON_MS == 0 && C1_BACK_DELTA == 500u);
        {
            ar_timed_plan_t p;
            auto_rail_t q = c3; q.manual_reference_column = 3u;
            assert(!auto_rail_timed_plan(&q, 2u, &p) && p.adjustment_ms == -500 &&
                   p.total_ms == R[3] - R[2] - 500u && p.dir_level == 1u);
            assert(!auto_rail_timed_plan(&q, 1u, &p) && p.adjustment_ms == 0 && p.total_ms == R[3] - R[1]);
        }

        /* GP18 tripped far past C3 is clamped to C3 + the seek allowance: never more. */
        ci.cmd = AR_CMD_C1; auto_rail_step(&c3, &ci, &o);  /* from tracked HOME */
        assert(c3.phase == AR_TIMED_DEADTIME);
        c3.move_start_tau_ms = T[3] + 9000u;               /* simulate a far-off time estimate */
        ci.cmd = AR_CMD_NONE;
        for (unsigned k = 0; k < 100; ++k) {
            ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o); auto_rail_record_output(&c3, ci.now_ms, o.duty);
        }
        ci.gp18_high = true; ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o);
        assert(c3.phase == AR_FAULT && !strcmp(c3.gp18_trip_label, "PAST_C3") &&
               c3.gp18_trip_tau_ms == T[3] + AUTO_RAIL_LIMIT_SEEK_PAST_C3_MAX_MS &&
               c3.gp18_return_on_ms == R[3] + AUTO_RAIL_LIMIT_SEEK_PAST_C3_MAX_MS);
        /* GP18 that never clears during the return stops it (wire open / wrong way). */
        ci.external_fault = ci.recovery_fault_only = true;
        while (!c3.gp18_returning) { ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o); }
        while (c3.phase != AR_FAULT) {
            ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o);
            auto_rail_record_output(&c3, ci.now_ms, o.duty);
            assert(c3.move_motor_on_ms <= AUTO_RAIL_GP18_RELEASE_MAX_ON_MS + 10u);
        }
        assert(o.duty == 0 && !c3.gp18_return_pending && !c3.gp18_returning &&
               !strcmp(c3.reason, "GP18_NOT_RELEASED_DURING_AUTO_RETURN") &&
               !strcmp(c3.gp18_return_state, "FAULT_DURING_RETURN_PWM_OFF"));
        for (unsigned k = 0; k < 1000; ++k) {              /* no second automatic return */
            ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o); assert(o.duty == 0);
        }
        ci.gp18_high = false; ci.external_fault = ci.recovery_fault_only = false;

        /* Hand press while idle at a tracked C1: wait for release, then C1->HOME time. */
        ci.cmd = AR_CMD_MANUAL_HOME; ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o);
        ci.cmd = AR_CMD_C1; auto_rail_step(&c3, &ci, &o);
        run_until_done(&c3, &ci, &o, 40000u);
        ci.gp18_high = true; ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o);
        assert(c3.phase == AR_FAULT && o.fault && c3.gp18_return_pending && c3.gp18_need_release &&
               !strcmp(c3.gp18_trip_label, "C1") && c3.gp18_return_on_ms == R[1] &&
               !strcmp(c3.gp18_return_state, "WAITING_FOR_GP18_RELEASE"));
        ci.external_fault = ci.recovery_fault_only = true;
        for (unsigned k = 0; k < 1000; ++k) {               /* held 5 s: no motion */
            ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o);
            assert(o.duty == 0 && c3.phase == AR_FAULT && c3.gp18_return_pending);
        }
        ci.gp18_high = false;
        const uint32_t released_at = ci.now_ms + 5u;
        while (c3.phase == AR_FAULT) { ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o); assert(o.duty == 0); }
        assert(ci.now_ms - released_at >= AUTO_RAIL_GP18_RETURN_DELAY_MS &&
               c3.gp18_returning && c3.planned_motor_on_ms == R[1] && c3.planned_dir_level == 1u);
        /* Pressing GP18 again during the return stops it: no second return. */
        for (unsigned k = 0; k < 200; ++k) {
            ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o); auto_rail_record_output(&c3, ci.now_ms, o.duty);
        }
        ci.gp18_high = true; ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o);
        assert(c3.phase == AR_FAULT && o.duty == 0 && !c3.gp18_return_pending &&
               !strcmp(c3.reason, "GP18_RETRIGGERED_DURING_AUTO_RETURN"));
        ci.gp18_high = false; ci.external_fault = ci.recovery_fault_only = false;

        /* Hand press DURING HOME->C2 around C1's time: estimate C1, wait for release. */
        ci.cmd = AR_CMD_MANUAL_HOME; ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o);
        ci.cmd = AR_CMD_C2; auto_rail_step(&c3, &ci, &o);
        ci.cmd = AR_CMD_NONE;
        while (c3.move_motor_on_ms < T[1]) {
            ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o); auto_rail_record_output(&c3, ci.now_ms, o.duty);
        }
        ci.gp18_high = true; ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o);
        assert(c3.phase == AR_FAULT && o.duty == 0 && c3.gp18_need_release &&
               !strcmp(c3.gp18_trip_label, "C1") &&
               c3.gp18_return_on_ms >= R[1] && c3.gp18_return_on_ms <= R[1] + 20u);
        /* STOP cancels a pending automatic return. */
        ci.gp18_high = false; ci.cmd = AR_CMD_STOP; ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o);
        ci.cmd = AR_CMD_NONE;
        assert(!c3.gp18_return_pending && !strcmp(c3.gp18_return_state, "CANCELLED_BY_STOP"));
        for (unsigned k = 0; k < 1000; ++k) { ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o); assert(o.duty == 0); }
        /* Without a known position GP18 only latches the fault (manual recovery). */
        assert(!c3.manual_reference_valid);
        ci.gp18_high = true; ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o);
        assert(!c3.gp18_return_pending && o.duty == 0);
        ci.gp18_high = false; ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o);

        /* A game-FSM fault stop (sent once when GP18 latches the fault) must not cancel a
         * GP18 return that waits with PWM off; it still stops a driving rail. STOP always does. */
        assert(!auto_rail_stop_applies(false, true, AR_FAULT) &&
               !auto_rail_stop_applies(false, true, AR_TIMED_DONE) &&
               auto_rail_stop_applies(false, true, AR_TIMED_MOVING) &&
               auto_rail_stop_applies(false, true, AR_TIMED_DEADTIME) &&
               auto_rail_stop_applies(true, false, AR_FAULT) && !auto_rail_stop_applies(false, false, AR_TIMED_MOVING));

        /* LEFT RETREAT (limit seek): from a known position drive LEFT past C3 until GP18,
         * then ONE automatic RIGHT run of C3->HOME + the measured time past C3. */
        {
            ar_timed_plan_t sp;
            assert(!strcmp(auto_rail_limit_seek_plan(&c3, &sp), "POSITION_REFERENCE_REQUIRED"));
            ci.cmd = AR_CMD_LIMIT_SEEK; ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o);
            assert(c3.phase == AR_REFUSED && o.duty == 0 &&
                   !strcmp(c3.reason, "LIMIT_SEEK_REQUIRES_KNOWN_POSITION"));
            ci.cmd = AR_CMD_MANUAL_HOME; auto_rail_step(&c3, &ci, &o);
            ci.cmd = AR_CMD_C2; auto_rail_step(&c3, &ci, &o);
            run_until_done(&c3, &ci, &o, 40000u);                 /* tracked C2 */
            assert(!auto_rail_limit_seek_plan(&c3, &sp) && sp.dir_level == 0u &&
                   sp.total_ms == T[3] - T[2] + AUTO_RAIL_LIMIT_SEEK_PAST_C3_MAX_MS);
            ci.external_fault = true; ci.cmd = AR_CMD_LIMIT_SEEK; auto_rail_step(&c3, &ci, &o);
            assert(c3.phase == AR_REFUSED && !strcmp(c3.reason, "LIMIT_SEEK_SAFETY_INTERLOCK") &&
                   c3.manual_reference_valid);
            ci.external_fault = false; auto_rail_step(&c3, &ci, &o);
            assert(c3.phase == AR_TIMED_DEADTIME && c3.limit_seeking && c3.column == 3u &&
                   c3.planned_dir_level == 0u && c3.planned_motor_on_ms == sp.total_ms &&
                   c3.planned_on_limit_ms == AUTO_RAIL_LIMIT_SEEK_MAX_ON_MS &&
                   c3.planned_wall_ms == AUTO_RAIL_LIMIT_SEEK_MOVE_TIMEOUT_MS &&
                   !strcmp(c3.reason, "LIMIT_SEEK_LEFT_TO_GP18_STARTED_POSITION_UNVERIFIED"));
            ci.cmd = AR_CMD_NONE;
            const uint32_t to_c3 = T[3] - T[2];
            while (c3.move_motor_on_ms < to_c3 + 4200u) {      /* bench: switch ~4.2 s past C3 */
                ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o);
                assert(c3.phase != AR_FAULT);
                if (o.duty) assert(o.dir_level == 0 && o.duty <= 35u);
                auto_rail_record_output(&c3, ci.now_ms, o.duty);
            }
            const uint32_t past = c3.move_motor_on_ms - to_c3;
            ci.gp18_high = true; ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o);
            assert(c3.phase == AR_FAULT && o.duty == 0 && o.fault && !c3.limit_seeking &&
                   !strcmp(c3.reason, "LIMIT_SEEK_GP18_REACHED_RETURN_PENDING") &&
                   c3.gp18_return_pending && !c3.gp18_need_release && !c3.manual_reference_valid &&
                   !strcmp(c3.gp18_trip_label, "PAST_C3") && c3.gp18_past_c3_ms == past &&
                   c3.gp18_return_on_ms == R[3] + past);
            ci.external_fault = ci.recovery_fault_only = true;
            const uint32_t hit_at = ci.now_ms;
            while (c3.phase == AR_FAULT && ci.now_ms - hit_at < 5000u) {
                ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o); assert(o.duty == 0);
            }
            assert(ci.now_ms - hit_at >= AUTO_RAIL_GP18_RETURN_DELAY_MS && c3.gp18_returning &&
                   c3.planned_dir_level == 1u && c3.planned_motor_on_ms == R[3] + past);
            {
                const uint32_t s = ci.now_ms;
                while (c3.phase != AR_TIMED_DONE && ci.now_ms - s < 40000u) {
                    if (c3.move_motor_on_ms >= 300u) ci.gp18_high = false; /* leaves the switch */
                    ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o);
                    assert(c3.phase != AR_FAULT);
                    if (o.duty) assert(o.dir_level == 1 && o.duty <= 35u);
                    auto_rail_record_output(&c3, ci.now_ms, o.duty);
                }
            }
            assert(c3.phase == AR_TIMED_DONE && o.duty == 0 &&
                   c3.move_motor_on_ms >= R[3] + past && c3.move_motor_on_ms <= R[3] + past + 10u &&
                   !strcmp(c3.reason, "GP18_AUTO_RETURN_HOME_DONE_FAULT_STILL_LATCHED") &&
                   c3.manual_reference_valid && c3.manual_reference_column == 0u);
            ci.cmd = AR_CMD_LIMIT_SEEK; auto_rail_step(&c3, &ci, &o); /* fault still latched */
            assert(c3.phase == AR_REFUSED && !strcmp(c3.reason, "LIMIT_SEEK_SAFETY_INTERLOCK"));
            ci.external_fault = ci.recovery_fault_only = false;    /* operator cleared it */

            /* From tracked HOME, GP18 never trips: PWM off at C3 + allowance, fault, no return. */
            ci.cmd = AR_CMD_LIMIT_SEEK; ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o);
            assert(c3.phase == AR_TIMED_DEADTIME &&
                   c3.planned_motor_on_ms == T[3] + AUTO_RAIL_LIMIT_SEEK_PAST_C3_MAX_MS &&
                   c3.planned_motor_on_ms <= AUTO_RAIL_LIMIT_SEEK_MAX_ON_MS);
            ci.cmd = AR_CMD_NONE;
            {
                const uint32_t s = ci.now_ms;
                while (c3.phase != AR_FAULT && ci.now_ms - s < 40000u) {
                    ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o);
                    auto_rail_record_output(&c3, ci.now_ms, o.duty);
                }
            }
            assert(c3.phase == AR_FAULT && o.duty == 0 && o.fault &&
                   !strcmp(c3.reason, "LIMIT_SEEK_GP18_NOT_FOUND_PWM_OFF") &&
                   !strcmp(c3.gp18_return_state, "SEEK_GP18_NOT_FOUND_NO_RETURN") &&
                   c3.move_motor_on_ms >= c3.planned_motor_on_ms &&
                   c3.move_motor_on_ms <= c3.planned_motor_on_ms + 10u &&
                   !c3.manual_reference_valid && !c3.gp18_return_pending && !c3.limit_seeking);
            for (unsigned k = 0; k < 1000; ++k) { ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o); assert(o.duty == 0); }

            /* Hand press during a seek from C1, well before C2: wait for release (C1->C2
             * estimate), not "switch reached"; STOP then cancels everything. */
            ci.cmd = AR_CMD_MANUAL_C1; ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o);
            ci.cmd = AR_CMD_LIMIT_SEEK; auto_rail_step(&c3, &ci, &o);
            assert(c3.phase == AR_TIMED_DEADTIME && c3.limit_seeking &&
                   c3.planned_motor_on_ms == T[3] - T[1] + AUTO_RAIL_LIMIT_SEEK_PAST_C3_MAX_MS);
            ci.cmd = AR_CMD_NONE;
            while (c3.move_motor_on_ms < 1000u) {
                ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o); auto_rail_record_output(&c3, ci.now_ms, o.duty);
            }
            ci.gp18_high = true; ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o);
            assert(c3.phase == AR_FAULT && o.duty == 0 && c3.gp18_return_pending && c3.gp18_need_release &&
                   !strcmp(c3.reason, "FAR_LIMIT_TRIGGERED") &&
                   !strcmp(c3.gp18_return_state, "WAITING_FOR_GP18_RELEASE"));
            ci.gp18_high = false; ci.cmd = AR_CMD_STOP; ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o);
            ci.cmd = AR_CMD_NONE;
            assert(c3.phase == AR_STOPPED && !c3.gp18_return_pending && !c3.limit_seeking);
            for (unsigned k = 0; k < 1000; ++k) { ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o); assert(o.duty == 0); }

            /* LEFT RETREAT from C1 reaching GP18: return = C3->HOME + time past C3 + the
             * signed from-C1 bench correction (-500 ms); the from-C2 run above had none. */
            assert(AUTO_RAIL_SEEK_RETURN_FROM_C1_EXTRA_ON_MS == -500 &&
                   AUTO_RAIL_SEEK_RETURN_FROM_C2_EXTRA_ON_MS == 0 &&
                   AUTO_RAIL_SEEK_RETURN_FROM_C3_EXTRA_ON_MS == 300);
            ci.cmd = AR_CMD_MANUAL_C1; ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o);
            ci.cmd = AR_CMD_LIMIT_SEEK; auto_rail_step(&c3, &ci, &o);
            assert(c3.phase == AR_TIMED_DEADTIME && c3.seek_from_column == 1u);
            ci.cmd = AR_CMD_NONE;
            {
                const uint32_t c1_to_c3 = T[3] - T[1];
                while (c3.move_motor_on_ms < c1_to_c3 + 4200u) {
                    ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o);
                    assert(c3.phase != AR_FAULT);
                    auto_rail_record_output(&c3, ci.now_ms, o.duty);
                }
                const uint32_t past_c1 = c3.move_motor_on_ms - c1_to_c3;
                ci.gp18_high = true; ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o);
                assert(c3.phase == AR_FAULT && !c3.gp18_need_release && c3.gp18_past_c3_ms == past_c1 &&
                       !strcmp(c3.reason, "LIMIT_SEEK_GP18_REACHED_RETURN_PENDING") &&
                       c3.gp18_return_on_ms == R[3] + past_c1 - 500u);
                ci.external_fault = ci.recovery_fault_only = true;
                while (!c3.gp18_returning) { ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o); assert(o.duty == 0); }
                assert(c3.planned_motor_on_ms == R[3] + past_c1 - 500u && c3.planned_dir_level == 1u);
                ci.cmd = AR_CMD_STOP; ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o);
                ci.cmd = AR_CMD_NONE;
                ci.gp18_high = false; ci.external_fault = ci.recovery_fault_only = false;
            }

            /* LEFT RETREAT from C3 reaching GP18: return = C3->HOME + time past C3 + the
             * from-C3 bench correction (+300 ms, bench 2026-12-16). */
            ci.cmd = AR_CMD_MANUAL_C3; ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o);
            ci.cmd = AR_CMD_LIMIT_SEEK; auto_rail_step(&c3, &ci, &o);
            assert(c3.phase == AR_TIMED_DEADTIME && c3.seek_from_column == 3u);
            ci.cmd = AR_CMD_NONE;
            {
                while (c3.move_motor_on_ms < 4200u) {
                    ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o);
                    assert(c3.phase != AR_FAULT);
                    auto_rail_record_output(&c3, ci.now_ms, o.duty);
                }
                const uint32_t past = c3.move_motor_on_ms;
                ci.gp18_high = true; ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o);
                assert(c3.phase == AR_FAULT && !c3.gp18_need_release && c3.gp18_past_c3_ms == past &&
                       c3.gp18_return_on_ms == R[3] + past + 300u);
                ci.external_fault = ci.recovery_fault_only = true;
                while (!c3.gp18_returning) { ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o); assert(o.duty == 0); }
                assert(c3.planned_motor_on_ms == R[3] + past + 300u && c3.planned_dir_level == 1u);
                ci.cmd = AR_CMD_STOP; ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o);
                ci.cmd = AR_CMD_NONE;
                ci.gp18_high = false; ci.external_fault = ci.recovery_fault_only = false;
            }

            /* STOP during a seek: PWM off, no return, position forgotten. */
            ci.cmd = AR_CMD_MANUAL_C3; ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o);
            ci.cmd = AR_CMD_LIMIT_SEEK; auto_rail_step(&c3, &ci, &o);
            assert(c3.planned_motor_on_ms == AUTO_RAIL_LIMIT_SEEK_PAST_C3_MAX_MS);
            ci.cmd = AR_CMD_NONE;
            for (unsigned k = 0; k < 200; ++k) {
                ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o); auto_rail_record_output(&c3, ci.now_ms, o.duty);
            }
            assert(c3.phase == AR_TIMED_MOVING && o.duty > 0);
            ci.cmd = AR_CMD_STOP; ci.now_ms += 5u; auto_rail_step(&c3, &ci, &o);
            assert(c3.phase == AR_STOPPED && o.duty == 0 && !c3.limit_seeking &&
                   !c3.manual_reference_valid && !c3.gp18_return_pending);
            ci.cmd = AR_CMD_NONE;
        }

        /* A plan that would exceed the 32 s C3 bound is refused before PWM. */
        auto_rail_init(&c3);
        c3.speed_cal[0][1] = (ar_speed_cal_t){true, 35u, 0.55f, 0.02f, 1u};
        ci.cmd = AR_CMD_MANUAL_HOME; auto_rail_step(&c3, &ci, &o);
        ci.cmd = AR_CMD_C3; auto_rail_step(&c3, &ci, &o);
        assert(c3.phase == AR_REFUSED && o.duty == 0 &&
               !strcmp(c3.reason, "C3_ROUTE_PLAN_EXCEEDS_WATCHDOG"));
        ci.cmd = AR_CMD_LIMIT_SEEK; auto_rail_step(&c3, &ci, &o);   /* seek is refused too */
        assert(c3.phase == AR_REFUSED && o.duty == 0 &&
               !strcmp(c3.reason, "LIMIT_SEEK_PLAN_EXCEEDS_WATCHDOG"));
    }

    auto_rail_t reverse;
    auto_rail_init(&reverse);
    ar_input_t ri = ready();
    ri.sonar_valid = false; ri.sonar_cm = NAN;
    ri.cmd = AR_CMD_MANUAL_HOME;
    auto_rail_step(&reverse, &ri, &o);
    reverse.speed_cal[0][1] = (ar_speed_cal_t){true, 35, 2.0f, 0.02f, 1};
    reverse.speed_cal[1][1] = (ar_speed_cal_t){true, 35, 0.862f, 0.02f, 2};
    ri.cmd = AR_CMD_C2; auto_rail_step(&reverse, &ri, &o);
    ri.cmd = AR_CMD_NONE;
    for (uint32_t ms = 5; ms < 10000 && reverse.phase != AR_TIMED_DONE; ms += 5) {
        ri.now_ms = ms;
        auto_rail_step(&reverse, &ri, &o);
        auto_rail_record_output(&reverse, ms, o.duty);
    }
    assert(reverse.phase == AR_TIMED_DONE && reverse.reverse_c2_ready);
    const uint32_t outbound_ms = reverse.last_home_c2_on_ms;
    assert(outbound_ms > 7000u && outbound_ms < MOTOR_MAX_ON_MS);
    ri.end_verified = false; ri.cmd = AR_CMD_REVERSE_C2;
    auto_rail_step(&reverse, &ri, &o);
    assert(reverse.phase == AR_REFUSED && reverse.reverse_c2_ready);
    /* Only a physically verified independent HOME cutoff permits the request. */
    ri.end_verified = true;
    reverse.speed_cal[1][1].cm_per_s = 2.0f;
    auto_rail_step(&reverse, &ri, &o);
    assert(reverse.phase == AR_REFUSED && !strcmp(reverse.reason,
           "REVERSE_C2_EQUAL_TIME_RIGHT_PROFILE_MISMATCH") && reverse.reverse_c2_ready);
    reverse.speed_cal[1][1].cm_per_s = 0.862f;
    auto_rail_step(&reverse, &ri, &o);
    assert(reverse.phase == AR_TIMED_DEADTIME && !reverse.reverse_c2_ready &&
           reverse.planned_dir_level == 1u && reverse.planned_motor_on_ms == outbound_ms);
    ri.cmd = AR_CMD_NONE;
    const uint32_t reverse_start_ms = ri.now_ms;
    for (uint32_t ms = reverse_start_ms + 5u;
         ms < reverse_start_ms + 11000u && reverse.phase != AR_TIMED_DONE; ms += 5u) {
        ri.now_ms = ms;
        auto_rail_step(&reverse, &ri, &o);
        if (o.duty) assert(o.dir_level == 1 && o.duty <= 35);
        auto_rail_record_output(&reverse, ms, o.duty);
    }
    assert(reverse.phase == AR_TIMED_DONE && o.duty == 0 &&
           reverse.move_motor_on_ms >= outbound_ms &&
           reverse.move_motor_on_ms <= outbound_ms + 5u && !reverse.reverse_c2_ready);
    ri.cmd = AR_CMD_REVERSE_C2;
    auto_rail_step(&reverse, &ri, &o);
    assert(reverse.phase == AR_REFUSED && o.duty == 0); /* no overlapping duplicate */
    auto_rail_t direct;
    auto_rail_init(&direct);
    ar_input_t di = ready();
    di.sonar_valid = false; di.sonar_cm = NAN;
    di.end_verified = di.targets_verified = di.coast_verified = false;
    direct.speed_cal[0][1] = (ar_speed_cal_t){true, 35, 2.02f / 1.505f, 0.02f, 1};
    di.cmd = AR_CMD_MANUAL_HOME; auto_rail_step(&direct, &di, &o);
    di.cmd = AR_CMD_C1; di.now_ms = 5;
    auto_rail_step(&direct, &di, &o);
    assert(direct.phase == AR_TIMED_DEADTIME && direct.column == 1 &&
           direct.planned_dir_level == 0 && o.duty == 0 &&
           direct.planned_adjustment_ms == 2000u);
    di.cmd = AR_CMD_NONE;
    for (uint32_t ms = 10; ms < 4000 && direct.phase != AR_TIMED_DONE; ms += 5) {
        di.now_ms = ms;
        auto_rail_step(&direct, &di, &o);
        auto_rail_record_output(&direct, ms, o.duty);
    }
    assert(direct.phase == AR_TIMED_DONE && direct.manual_reference_valid &&
           direct.manual_reference_column == 1u && o.duty == 0);
    di.cmd = AR_CMD_MANUAL_HOME;
    auto_rail_step(&direct, &di, &o);
    assert(direct.phase == AR_IDLE && direct.manual_reference_valid &&
           direct.manual_home_confirmed && direct.manual_reference_column == 0u);
    di.cmd = AR_CMD_C2;
    auto_rail_step(&direct, &di, &o);
    assert(direct.phase == AR_TIMED_DEADTIME && direct.column == 2u &&
           direct.planned_adjustment_ms == 5000u);
    auto_rail_init(&direct);
    di.now_ms = 0; di.cmd = AR_CMD_MANUAL_HOME;
    auto_rail_step(&direct, &di, &o);
    di.cmd = AR_CMD_C2; di.now_ms = AUTO_RAIL_MANUAL_REFERENCE_LEASE_MS + 1u;
    auto_rail_step(&direct, &di, &o);
    assert(direct.phase == AR_REFUSED && !direct.manual_reference_valid &&
           !strcmp(direct.reason, "MANUAL_REFERENCE_EXPIRED_RECONFIRM"));
    /* The completed HOME->C2 run left a tracked C2: C2->C1 chains without a new
     * confirmation (RIGHT, no PWM before the reversal dead time). */
    ti.cmd = AR_CMD_C1;
    auto_rail_step(&timed, &ti, &o);
    assert(timed.phase == AR_TIMED_DEADTIME && timed.column == 1u &&
           timed.planned_dir_level == 1u && o.duty == 0);
    auto_rail_init(&timed);
    ti.now_ms = 0; ti.cmd = AR_CMD_MANUAL_HOME;
    auto_rail_step(&timed, &ti, &o);
    ti.cmd = AR_CMD_ARM; auto_rail_step(&timed, &ti, &o);
    timed.speed_cal[0][1] = (ar_speed_cal_t){true, 35, 2.02f / 1.505f, 0.02f, 1};
    ti.cmd = AR_CMD_C1; auto_rail_step(&timed, &ti, &o);
    assert(timed.phase == AR_TIMED_DEADTIME && timed.column == 1 &&
           timed.planned_dir_level == 0 && timed.planned_motor_on_ms > 2400 &&
           timed.planned_motor_on_ms < 2500 && timed.planned_adjustment_ms == 2000u);
    ti.cmd = AR_CMD_NONE; ti.now_ms = 400; ti.sonar_valid = true; ti.sonar_cm = 2.7f;
    auto_rail_step(&timed, &ti, &o);
    assert(timed.phase == AR_TIMED_MOVING && o.dir_level == 0 && o.duty > 0);
    ti.now_ms = 405; ti.sonar_valid = false; ti.sonar_cm = NAN;
    auto_rail_step(&timed, &ti, &o);
    assert(timed.phase == AR_TIMED_MOVING && o.duty > 0);
    auto_rail_init(&timed);
    ti.now_ms = 0; ti.cmd = AR_CMD_MANUAL_C1;
    auto_rail_step(&timed, &ti, &o);
    assert(timed.manual_reference_valid && timed.manual_reference_column == 1 &&
           !timed.manual_home_confirmed);
    ti.cmd = AR_CMD_ARM; auto_rail_step(&timed, &ti, &o);
    timed.speed_cal[0][1] = (ar_speed_cal_t){true, 35, 1.0f, 0.02f, 1};
    ti.cmd = AR_CMD_C2; auto_rail_step(&timed, &ti, &o);
    assert(timed.phase == AR_TIMED_DEADTIME &&
           fabsf(timed.planned_travel_cm - 7.0f) < 0.001f &&
           timed.planned_adjustment_ms == 0u);
    auto_rail_init(&timed);
    ti.now_ms = 0; ti.cmd = AR_CMD_MANUAL_C2;
    auto_rail_step(&timed, &ti, &o);
    ti.cmd = AR_CMD_ARM; auto_rail_step(&timed, &ti, &o);
    timed.speed_cal[1][1] = (ar_speed_cal_t){true, 35, 1.0f, 0.02f, 1};
    /* C2->HOME mirrors HOME->C2, so it needs the saved LEFT profile, not a RIGHT one. */
    ti.cmd = AR_CMD_HOME; auto_rail_step(&timed, &ti, &o);
    assert(timed.phase == AR_REFUSED &&
           !strcmp(timed.reason, "MEASURED_LEFT_CRUISE_CALIBRATION_REQUIRED"));
    ti.cmd = AR_CMD_ARM; auto_rail_step(&timed, &ti, &o);
    ti.cmd = AR_CMD_C3; auto_rail_step(&timed, &ti, &o);
    assert(timed.phase == AR_REFUSED &&
           !strcmp(timed.reason, "MEASURED_LEFT_CRUISE_CALIBRATION_REQUIRED"));
    /* The slower saved profile fits only the route-specific 16 s C2 bound.
     * The duty still comes from the record, not a nominal 15% setting. */
    auto_rail_init(&timed);
    ti.now_ms = 0; ti.cmd = AR_CMD_MANUAL_HOME;
    auto_rail_step(&timed, &ti, &o);
    ti.cmd = AR_CMD_ARM; auto_rail_step(&timed, &ti, &o);
    timed.speed_cal[0][1] = (ar_speed_cal_t){true, 35, 0.75f, 0.02f, 1};
    ti.cmd = AR_CMD_C2; auto_rail_step(&timed, &ti, &o);
    assert(timed.phase == AR_TIMED_DEADTIME && o.duty == 0 &&
           timed.planned_motor_on_ms > 15000u &&
           timed.planned_motor_on_ms < AUTO_RAIL_TIMED_HOME_C2_MAX_ON_MS &&
           timed.planned_adjustment_ms == 5000u);
    auto_rail_init(&timed);
    ti.now_ms = 0; ti.cmd = AR_CMD_MANUAL_HOME;
    auto_rail_step(&timed, &ti, &o);
    timed.speed_cal[0][1] = (ar_speed_cal_t){true, 35, 0.55f, 0.02f, 1};
    ti.cmd = AR_CMD_C2; auto_rail_step(&timed, &ti, &o);
    assert(timed.phase == AR_REFUSED && o.duty == 0 &&
           !strcmp(timed.reason, "TIMED_PLAN_EXCEEDS_ROUTE_WATCHDOG"));
    auto_rail_init(&timed);
    ti.now_ms = 0; ti.cmd = AR_CMD_MANUAL_HOME; ti.gp18_high = true;
    auto_rail_step(&timed, &ti, &o);
    assert(timed.phase == AR_REFUSED && !timed.manual_home_confirmed);
    ti.gp18_high = false; ti.cmd = AR_CMD_MANUAL_HOME;
    auto_rail_step(&timed, &ti, &o);
    ti.cmd = AR_CMD_ARM; auto_rail_step(&timed, &ti, &o);
    timed.speed_cal[0][1] = (ar_speed_cal_t){true, 35, 1.0f, 0, 1};
    ti.cmd = AR_CMD_C2; auto_rail_step(&timed, &ti, &o);
    ti.cmd = AR_CMD_NONE; ti.now_ms = 400; ti.gp18_high = true;
    auto_rail_step(&timed, &ti, &o);
    assert(timed.phase == AR_FAULT && o.duty == 0);
    ti.gp18_high = false;
    auto_rail_init(&timed);
    ti.now_ms = 0; ti.cmd = AR_CMD_MANUAL_HOME;
    auto_rail_step(&timed, &ti, &o);
    ti.cmd = AR_CMD_ARM; auto_rail_step(&timed, &ti, &o);
    timed.speed_cal[0][1] = (ar_speed_cal_t){true, 35, 1.0f, 0, 1};
    ti.cmd = AR_CMD_C2; auto_rail_step(&timed, &ti, &o);
    ti.cmd = AR_CMD_NONE; ti.now_ms = 500; ti.link_up = false;
    auto_rail_step(&timed, &ti, &o);
    assert(timed.phase == AR_FAULT && o.duty == 0 &&
           !strcmp(timed.terminal_reason, "LINK_LOST"));
    ti.link_up = true;
    auto_rail_init(&timed);
    ti.now_ms = 0; ti.cmd = AR_CMD_MANUAL_HOME;
    auto_rail_step(&timed, &ti, &o);
    ti.cmd = AR_CMD_ARM; auto_rail_step(&timed, &ti, &o);
    timed.speed_cal[0][1] = (ar_speed_cal_t){true, 35, 1.0f, 0, 1};
    ti.cmd = AR_CMD_C2; auto_rail_step(&timed, &ti, &o);
    ti.cmd = AR_CMD_STOP; ti.now_ms = 500;
    auto_rail_step(&timed, &ti, &o);
    assert(timed.phase == AR_STOPPED && o.duty == 0 &&
           !timed.manual_home_confirmed && !timed.timed_only);
    auto_rail_init(&r);
    assert(auto_rail_cal_save_block(AR_STOPPED, true, true, true, false, false, false) == NULL);
    assert(auto_rail_cal_save_block(AR_IDLE, true, true, true, false, false, false) == NULL);
    assert(!strcmp(auto_rail_cal_save_block(AR_MOVING, true, true, true, false, false, false),
                   "CAL_SAVE_RAIL_SESSION_ACTIVE"));
    assert(!strcmp(auto_rail_cal_save_block(AR_STOPPED, false, true, true, false, false, false),
                   "CAL_SAVE_MOTOR_OUTPUT_NOT_OFF"));
    assert(!strcmp(auto_rail_cal_save_block(AR_STOPPED, true, false, true, false, false, false),
                   "CAL_SAVE_WAIT_FOR_JOG_SETTLE"));
    assert(!strcmp(auto_rail_cal_save_block(AR_STOPPED, true, true, true, true, false, false),
                   "CAL_SAVE_GP18_HIGH_OR_DISCONNECTED"));
    assert(!strcmp(auto_rail_cal_save_block(AR_STOPPED, true, true, true, false, true, false),
                   "CAL_SAVE_FAULT_LATCHED"));
    assert(!strcmp(auto_rail_cal_save_block(AR_STOPPED, true, true, true, false, false, true),
                   "CAL_SAVE_ACTUATOR_CYCLE_ACTIVE"));
    /* A real-sized LEFT cruise witness needs no RIGHT profile to plan HOME -> C2.
     * Its 2.02 cm / 1505 ms result is a measurement, never a firmware default. */
    auto_rail_t measured;
    auto_rail_init(&measured);
    ar_input_t mi = ready();
    mi.cmd = AR_CMD_CAL_GUIDE; mi.sonar_cm = 8.0f;
    auto_rail_step(&measured, &mi, &o);
    mi.cmd = AR_CMD_NONE; mi.jog_phase = 3; mi.jog_dir_level = 0;
    mi.jog_duty_pct = mi.jog_max_actual_duty = 35;
    mi.jog_motor_on_ms = 1505; mi.jog_result_seq = 1;
    mi.jog_settle_samples = 3; mi.jog_settle_spread_cm = 0.02f;
    mi.jog_start_cm = 8.0f; mi.jog_pwm_off_cm = 10.02f; mi.jog_end_cm = 10.04f;
    auto_rail_step(&measured, &mi, &o);
    assert(measured.speed_cal[0][1].valid);
    assert(fabsf(measured.speed_cal[0][1].cm_per_s - 2.02f / 1.505f) < 0.001f);
    assert(auto_rail_cal_save_block(measured.phase, true, true, true, false, false, false) == NULL);
    /* A separately saved but very slow approach profile made the old 3 cm
     * split exceed 9 s despite a feasible 35% cruise-only C2 move. */
    measured.speed_cal[0][0] = (ar_speed_cal_t){true, 20u, 0.20f, 0.02f, 2u};
    measured.home_witnessed = true; measured.home_ref_cm = HOME_SONAR_CM;
    mi.sonar_cm = HOME_SONAR_CM; mi.jog_phase = 0; mi.cmd = AR_CMD_ARM;
    mi.end_verified = mi.targets_verified = mi.coast_verified = false;
    auto_rail_step(&measured, &mi, &o);
    assert(measured.phase == AR_ARMED && measured.left_only);
    mi.cmd = AR_CMD_C2; tick(&measured, &mi, &o, 20, HOME_SONAR_CM);
    assert(measured.phase == AR_MOVING && measured.column == 2);
    assert(measured.planned_motor_on_ms > 5500 && measured.planned_motor_on_ms < 6000);
    assert(measured.planned_travel_cm == COLUMN2_SONAR_CM - HOME_SONAR_CM);
    assert(!measured.use_approach_profile && measured.planned_approach_ms == 0);
    assert(measured.planned_ramp_ms == 35u * PERIOD_MOTOR_MS);
    assert(measured.planned_motor_on_ms == measured.planned_cruise_ms + measured.planned_ramp_ms);
    mi.cmd = AR_CMD_NONE; tick(&measured, &mi, &o, 30, HOME_SONAR_CM);
    assert(o.dir_level == 0 && o.duty > 0);
    tick(&measured, &mi, &o, 200, COLUMN1_SONAR_CM);
    assert(measured.phase == AR_MOVING && o.dir_level == 0 && o.duty > 0);
    tick(&measured, &mi, &o, 400, 8.0f);
    assert(measured.phase == AR_APPROACHING && o.dir_level == 0);
    for (uint32_t t = 405; t <= 600; t += 5) tick(&measured, &mi, &o, t, 8.0f);
    assert(measured.phase == AR_APPROACHING && o.duty == 35); /* no 20% creep */
    auto_rail_t truly_slow;
    auto_rail_init(&truly_slow);
    truly_slow.home_witnessed = true; truly_slow.home_ref_cm = HOME_SONAR_CM;
    truly_slow.speed_cal[0][1] = (ar_speed_cal_t){true, 35u, 0.30f, 0.02f, 1u};
    ar_input_t si = ready(); si.sonar_cm = HOME_SONAR_CM;
    si.end_verified = si.targets_verified = si.coast_verified = false;
    si.cmd = AR_CMD_ARM; auto_rail_step(&truly_slow, &si, &o);
    si.cmd = AR_CMD_C2; tick(&truly_slow, &si, &o, 10, HOME_SONAR_CM);
    assert(truly_slow.phase == AR_REFUSED && o.duty == 0);
    assert(truly_slow.planned_motor_on_ms > AUTO_RAIL_SUPERVISED_LEFT_MAX_ON_MS);
    assert(!strcmp(truly_slow.terminal_reason, "CALIBRATED_PLAN_EXCEEDS_MOTOR_WATCHDOG"));
    /* The live screenshot's saved ~0.75 cm/s profile needs about 10.3 s.
     * It must be allowed for supervised LEFT C2 but retain a finite cap. */
    auto_rail_t live_speed;
    auto_rail_init(&live_speed);
    live_speed.home_witnessed = true; live_speed.home_ref_cm = HOME_SONAR_CM;
    live_speed.speed_cal[0][1] = (ar_speed_cal_t){true, 35u, 0.75f, 0.02f, 1u};
    ar_input_t li = ready(); li.sonar_cm = HOME_SONAR_CM;
    li.end_verified = li.targets_verified = li.coast_verified = false;
    li.cmd = AR_CMD_ARM; auto_rail_step(&live_speed, &li, &o);
    li.cmd = AR_CMD_C2; tick(&live_speed, &li, &o, 10, HOME_SONAR_CM);
    assert(live_speed.phase == AR_MOVING && live_speed.column == 2 && o.duty == 0);
    assert(live_speed.planned_motor_on_ms > MOTOR_MAX_ON_MS &&
           live_speed.planned_motor_on_ms < AUTO_RAIL_SUPERVISED_LEFT_MAX_ON_MS);
    assert(live_speed.planned_approach_ms == 0 && live_speed.planned_ramp_ms == 175);
    li.cmd = AR_CMD_NONE;
    tick(&live_speed, &li, &o, 30, 2.00f);
    assert(live_speed.phase == AR_MOVING && o.duty > 0); /* stationary HOME jitter */
    tick(&live_speed, &li, &o, 40, 2.30f);
    for (uint32_t t = 1000; t <= 9000; t += 1000)
        tick(&live_speed, &li, &o, t, HOME_SONAR_CM + 0.72f * (float)(t / 1000));
    tick(&live_speed, &li, &o, 10100, 9.10f);
    assert(live_speed.phase == AR_APPROACHING && o.dir_level == 0 && o.duty > 0);
    tick(&live_speed, &li, &o, AUTO_RAIL_SUPERVISED_LEFT_MOVE_TIMEOUT_MS + 10u, 9.10f);
    assert(live_speed.phase == AR_FAULT && o.duty == 0 &&
           !strcmp(live_speed.reason, "MOVE_TIMEOUT"));
    auto_rail_t wrong_left;
    auto_rail_init(&wrong_left);
    wrong_left.home_witnessed = true; wrong_left.home_ref_cm = HOME_SONAR_CM;
    wrong_left.speed_cal[0][1] = live_speed.speed_cal[0][1];
    ar_input_t wi = ready(); wi.sonar_cm = 5.00f;
    wi.end_verified = wi.targets_verified = wi.coast_verified = false;
    wi.cmd = AR_CMD_ARM; auto_rail_step(&wrong_left, &wi, &o);
    wi.cmd = AR_CMD_C2; tick(&wrong_left, &wi, &o, 10, 5.00f);
    wi.cmd = AR_CMD_NONE; tick(&wrong_left, &wi, &o, 30, 4.30f);
    assert(wrong_left.phase == AR_MOVING && o.duty > 0);
    tick(&wrong_left, &wi, &o, 100, 4.20f);
    assert(wrong_left.phase == AR_FAULT && o.duty == 0 &&
           !strcmp(wrong_left.reason, "WRONG_DIRECTION"));
    assert(!r.speed_cal[0][0].valid && !r.speed_cal[1][1].valid);
    /* 27 RPM yields only shaft rev/s; linear cm/s requires physical pulley and load data. */
    assert(fabsf(27.0f / 60.0f - 0.45f) < 0.001f);
    assert(fabsf(60.0f / 27.0f - 2.22222f) < 0.001f);
    /* Calibration is accepted only from a stopped, sonar-observed, PWM-timed jog. */
    ar_input_t ci = ready(); ci.jog_phase = 3; ci.jog_dir_level = 0;
    ci.jog_duty_pct = ci.jog_max_actual_duty = 20;
    ci.jog_motor_on_ms = 500; ci.jog_result_seq = 4;
    ci.jog_settle_samples = 3; ci.jog_settle_spread_cm = 0.04f;
    ci.jog_start_cm = 8.0f; ci.jog_pwm_off_cm = 8.6f; ci.jog_end_cm = 8.65f;
    ci.cmd = AR_CMD_CAL_APPROACH; auto_rail_step(&r, &ci, &o);
    assert(r.speed_cal[0][0].valid && fabsf(r.speed_cal[0][0].cm_per_s - 1.2f) < .001f);
    assert(fabsf(r.speed_cal[0][0].coast_cm - .05f) < .001f);
    auto_rail_step(&r, &ci, &o);
    assert(r.phase == AR_REFUSED && !strcmp(r.reason, "CAL_JOG_ALREADY_CAPTURED"));
    ci.jog_result_seq = 5; ci.jog_duty_pct = ci.jog_max_actual_duty = 25;
    ci.cmd = AR_CMD_CAL_CRUISE; auto_rail_step(&r, &ci, &o);
    assert(r.speed_cal[0][1].valid && r.speed_cal[0][1].duty_pct == 25);
    ci.jog_result_seq = 6; ci.jog_dir_level = 1; ci.jog_pwm_off_cm = 7.4f;
    ci.jog_end_cm = 7.35f; ci.jog_duty_pct = ci.jog_max_actual_duty = 20;
    ci.cmd = AR_CMD_CAL_APPROACH; auto_rail_step(&r, &ci, &o);
    assert(r.speed_cal[1][0].valid);
    ci.jog_result_seq = 7; ci.jog_duty_pct = ci.jog_max_actual_duty = 25;
    ci.cmd = AR_CMD_CAL_CRUISE; auto_rail_step(&r, &ci, &o);
    assert(r.speed_cal[1][1].valid);
    ci.jog_result_seq = 8; ci.jog_phase = 2;
    auto_rail_step(&r, &ci, &o);
    assert(r.phase == AR_REFUSED && !strcmp(r.reason, "CAL_WAIT_FOR_SETTLED_JOG"));
    auto_rail_init(&r); ci = ready(); ci.cmd = AR_CMD_ARM;
    r.home_witnessed = true; r.home_ref_cm = HOME_SONAR_CM;
    auto_rail_step(&r, &ci, &o); ci.cmd = AR_CMD_C2;
    tick(&r, &ci, &o, 10, HOME_SONAR_CM);
    assert(r.phase == AR_REFUSED && !strcmp(r.reason, "MEASURED_DIRECTION_SPEED_CALIBRATION_REQUIRED"));
    /* Guided capture needs no operator click after release, and a single
     * measured cruise duty can plan a supervised LEFT C2 move. */
    auto_rail_init(&r); ci = ready(); ci.sonar_cm = 8.0f;
    ci.cmd = AR_CMD_CAL_GUIDE; auto_rail_step(&r, &ci, &o);
    assert(r.calibration_armed && r.phase == AR_IDLE);
    ci.cmd = AR_CMD_NONE; ci.jog_phase = 3; ci.jog_dir_level = 0;
    ci.jog_duty_pct = ci.jog_max_actual_duty = 35;
    ci.jog_motor_on_ms = 500; ci.jog_result_seq = 10;
    ci.jog_settle_samples = 3; ci.jog_settle_spread_cm = 0.05f;
    ci.jog_start_cm = 9.1f; ci.jog_pwm_off_cm = 8.9f; ci.jog_end_cm = 8.8f;
    auto_rail_step(&r, &ci, &o);
    assert(!r.speed_cal[0][1].valid &&
           !strcmp(r.calibration_reason, "CAL_TRAVEL_BELOW_SONAR_NOISE_FLOOR"));
    ci.jog_phase = 5; ci.jog_reason = "OBSERVED_OPPOSITE_SONAR_DIRECTION";
    ci.jog_result_seq = 11;
    auto_rail_step(&r, &ci, &o);
    assert(!r.speed_cal[0][1].valid &&
           !strcmp(r.calibration_reason, "OBSERVED_OPPOSITE_SONAR_DIRECTION"));
    ci.jog_phase = 3;
    ci.jog_result_seq = 12; ci.jog_start_cm = 8.0f;
    ci.jog_pwm_off_cm = 8.7f; ci.jog_end_cm = 8.75f;
    ci.jog_settle_spread_cm = 0.35f;
    auto_rail_step(&r, &ci, &o);
    assert(!r.speed_cal[0][1].valid && !strcmp(r.calibration_reason, "CAL_SETTLED_SONAR_UNSTABLE"));
    ci.jog_settle_spread_cm = 0.05f;
    ci.jog_result_seq = 13; ci.jog_start_cm = 8.0f;
    ci.jog_pwm_off_cm = 8.7f; ci.jog_end_cm = 8.75f;
    auto_rail_step(&r, &ci, &o);
    assert(r.speed_cal[0][1].valid && !r.speed_cal[0][0].valid &&
           r.speed_cal[0][1].duty_pct == 35 && !r.calibration_saved);
    auto_rail_step(&r, &ci, &o);
    assert(r.speed_cal[0][1].source_jog_seq == 13); /* retained, no duplicate capture */
    r.home_witnessed = true; r.home_ref_cm = HOME_SONAR_CM;
    ci.jog_phase = 0; ci.sonar_cm = HOME_SONAR_CM; ci.cmd = AR_CMD_ARM;
    auto_rail_step(&r, &ci, &o); assert(r.phase == AR_ARMED && !r.calibration_armed);
    ci.cmd = AR_CMD_C2; tick(&r, &ci, &o, 20, HOME_SONAR_CM);
    assert(r.phase == AR_MOVING && r.column == 2 && r.planned_motor_on_ms > 0);
    ci.cmd = AR_CMD_NONE; tick(&r, &ci, &o, 25, HOME_SONAR_CM);
    assert(o.dir_level == 0 && o.duty > 0);
    tick(&r, &ci, &o, 100, COLUMN1_SONAR_CM);
    assert(r.phase == AR_MOVING && o.dir_level == 0 && o.duty > 0); /* C2 command passes C1 */
    fixture_init(&r); ci = ready(); ci.cmd = AR_CMD_ARM;
    auto_rail_step(&r, &ci, &o); ci.cmd = AR_CMD_C2;
    tick(&r, &ci, &o, 10, HOME_SONAR_CM);
    assert(r.phase == AR_MOVING && r.planned_motor_on_ms > 0 && r.planned_motor_on_ms < MOTOR_MAX_ON_MS);
    ci.cmd = AR_CMD_NONE; r.move_motor_on_ms = r.planned_motor_on_ms;
    tick(&r, &ci, &o, 500, 8.0f);
    assert(r.phase == AR_STOPPING && o.duty == 0 &&
           !strcmp(r.reason, "CALIBRATED_TIME_REACHED_PWM_OFF_VERIFY_PENDING"));
    tick(&r, &ci, &o, 700, 8.0f); tick(&r, &ci, &o, 720, 8.0f);
    assert(r.phase != AR_ARRIVED); /* A timer cannot certify a false C2 arrival. */
    assert(MOTOR_DIR_LEVEL_RIGHT == 1 && MOTOR_DIR_LEVEL_SONAR_INCREASE == 0);
    assert(auto_rail_busy(AR_MOVING) && auto_rail_busy(AR_SENSOR_PAUSE) &&
           !auto_rail_busy(AR_ARRIVED) && !auto_rail_busy(AR_FAULT));
    fixture_init(&r);
    assert(r.phase == AR_IDLE && auto_rail_tolerance(1) < 0.3f);
    assert(fabsf(auto_rail_tolerance(2) - 0.5f) < 0.001f);
    assert(COLUMN1_SONAR_CM - auto_rail_tolerance(1) > AUTO_RAIL_HOME_WITNESS_MAX_CM);
    assert(COLUMN3_SONAR_CM + auto_rail_tolerance(3) <= 16.301f);
    i.home_installed = false; i.end_verified = false; i.cmd = AR_CMD_ARM;
    auto_rail_step(&r, &i, &o);
    assert(r.phase == AR_ARMED && r.left_only && o.duty == 0);
    i.end_verified = true; r.home_witnessed = false; auto_rail_step(&r, &i, &o);
    assert(r.phase == AR_REFUSED && r.reason && !strcmp(r.reason, "HOME_WITNESS_OR_MANUAL_CONFIRMATION_REQUIRED"));
    i.cmd = AR_CMD_HOME_REF; i.sonar_cm = HOME_SONAR_CM; auto_rail_step(&r, &i, &o);
    assert(r.phase == AR_HOME_CHECK && o.duty == 0);
    i.cmd = AR_CMD_NONE;
    const float home_window[] = {2.30f, 2.00f, 2.31f, 2.70f, 2.29f,
                                 2.30f, 2.32f, 2.00f, 2.30f};
    for (unsigned k = 0; k < 9; ++k) tick(&r, &i, &o, 20u + 70u * k, home_window[k]);
    assert(r.home_witnessed && r.phase == AR_IDLE && fabsf(r.home_ref_cm - 2.15f) < 0.011f);
    assert(r.home_samples == 9 && r.home_inliers == 6 && r.home_spread_cm <= 0.301f);
    auto_rail_t edge_home;
    auto_rail_init(&edge_home);
    ar_input_t edge = ready(); edge.cmd = AR_CMD_HOME_REF; edge.sonar_cm = 2.00f;
    auto_rail_step(&edge_home, &edge, &o);
    assert(edge_home.phase == AR_HOME_CHECK); /* inclusive lower HOME boundary */
    auto_rail_init(&edge_home); edge.sonar_cm = 2.31f;
    auto_rail_step(&edge_home, &edge, &o);
    assert(edge_home.phase == AR_REFUSED); /* outside 2.00..2.30 band */
    i.now_ms = 0; i.cmd = AR_CMD_ARM; auto_rail_step(&r, &i, &o);
    assert(r.phase == AR_ARMED && o.duty == 0);
    i.cmd = AR_CMD_C2; tick(&r, &i, &o, 10, 5.0f);
    assert(r.phase == AR_MOVING && r.column == 2);
    i.cmd = AR_CMD_NONE; tick(&r, &i, &o, 15, 5.0f);
    assert(o.duty > 0 && o.duty <= AUTO_RAIL_START_DUTY_PCT && o.dir_level == 0); /* HOME -> C2: physical LEFT */
    auto_rail_record_output(&r, 15, o.duty);
    auto_rail_record_output(&r, 25, o.duty + 1);
    assert(r.move_id == 1 && r.move_motor_on_ms == 10 && r.move_max_actual_duty == o.duty + 1);
    tick(&r, &i, &o, 200, 6.0f); assert(o.duty > 0);
    tick(&r, &i, &o, 400, 9.0f); assert(r.phase == AR_APPROACHING && o.duty > 0 && o.duty <= 20u);
    tick(&r, &i, &o, 600, 9.84f); assert(r.phase == AR_STOPPING && o.duty == 0);
    tick(&r, &i, &o, 760, 9.85f); assert(r.phase == AR_VERIFY);
    tick(&r, &i, &o, 800, 9.91f); tick(&r, &i, &o, 840, 9.88f);
    tick(&r, &i, &o, 880, 9.92f);
    assert(r.phase == AR_ARRIVED && o.duty == 0);
    assert(fabsf(r.stop_position_cm - 9.84f) < 0.01f);
    assert(fabsf(r.observed_coast_cm - 0.08f) < 0.01f);
    /* Arrival needs three agreeing stopped echoes; ordinary in-band jitter is not enough. */
    fixture_init(&r); i = ready(); i.sonar_cm = 9.9f; i.cmd = AR_CMD_ARM;
    auto_rail_step(&r, &i, &o); i.cmd = AR_CMD_C2; tick(&r, &i, &o, 10, 9.9f);
    i.cmd = AR_CMD_NONE; tick(&r, &i, &o, 200, 9.9f);
    tick(&r, &i, &o, 220, 9.5f); tick(&r, &i, &o, 240, 10.3f);
    tick(&r, &i, &o, 260, 9.9f); assert(r.phase == AR_VERIFY);
    tick(&r, &i, &o, 280, 9.9f); tick(&r, &i, &o, 300, 9.9f);
    assert(r.phase == AR_ARRIVED && o.duty == 0);
    fixture_init(&r); i = ready(); i.cmd = AR_CMD_ARM; auto_rail_step(&r, &i, &o);
    i.cmd = AR_CMD_C2; tick(&r, &i, &o, 10, 5.0f);
    i.cmd = AR_CMD_NONE; tick(&r, &i, &o, 15, 5.0f);
    i.link_up = false; tick(&r, &i, &o, 20, 5.1f);
    assert(r.phase == AR_FAULT && o.duty == 0 && o.fault); /* owning USB/Wi-Fi link lost */
    i = ready();
    fixture_init(&r); i.cmd = AR_CMD_ARM; auto_rail_step(&r, &i, &o);
    i.cmd = AR_CMD_C2; tick(&r, &i, &o, 10, 5.0f);
    i.cmd = AR_CMD_NONE; tick(&r, &i, &o, 15, 5.0f);
    i.cmd = AR_CMD_STOP; tick(&r, &i, &o, 16, 5.0f);
    assert(r.phase == AR_STOPPED);
    /* Reset fixtures before testing wrong-direction feedback. */
    i = ready();
    fixture_init(&r); i.sonar_cm = 9.92f; i.cmd = AR_CMD_ARM;
    auto_rail_step(&r, &i, &o);
    i.cmd = AR_CMD_C3; tick(&r, &i, &o, 910, 9.92f);
    i.cmd = AR_CMD_NONE; tick(&r, &i, &o, 920, 9.92f);
    assert(o.dir_level == 0); /* C2 -> C3 LEFT increases echo */
    tick(&r, &i, &o, 930, 9.3f);
    assert(r.phase == AR_FAULT && o.duty == 0 && o.fault); /* wrong direction */
    assert(r.terminal_reason && !strcmp(r.terminal_reason, "WRONG_DIRECTION"));
    i.cmd = AR_CMD_STOP; tick(&r, &i, &o, 935, 9.3f);
    assert(r.phase == AR_STOPPED && !strcmp(r.terminal_reason, "WRONG_DIRECTION"));
    fixture_init(&r); i = ready(); i.cmd = AR_CMD_ARM; auto_rail_step(&r, &i, &o);
    i.cmd = AR_CMD_C2; tick(&r, &i, &o, 10, 5.0f);
    i.cmd = AR_CMD_NONE; tick(&r, &i, &o, 15, 5.0f);
    i.gp18_high = true; tick(&r, &i, &o, 20, 5.1f);
    assert(r.phase == AR_FAULT && o.duty == 0);
    assert(r.home_witnessed && !strcmp(r.reason, "FAR_LIMIT_TRIGGERED"));
    i.external_fault = i.recovery_fault_only = true; i.cmd = AR_CMD_RETREAT;
    tick(&r, &i, &o, 25, 5.1f);
    assert(r.retreating && r.column == 0 && o.duty == 0);
    i.cmd = AR_CMD_NONE; tick(&r, &i, &o, 400, 5.1f);
    assert(o.dir_level == 1 && o.duty > 0); /* far limit -> HOME RIGHT decreases echo */
    i.gp18_high = false; tick(&r, &i, &o, 600, 3.8f);
    tick(&r, &i, &o, 800, 2.31f); assert(r.phase == AR_STOPPING);
    tick(&r, &i, &o, 1000, 2.31f); assert(r.phase == AR_VERIFY);
    tick(&r, &i, &o, 1020, 2.30f); tick(&r, &i, &o, 1040, 2.30f);
    tick(&r, &i, &o, 1060, 2.31f); assert(r.phase == AR_ARRIVED && !r.retreating);
    fixture_init(&r); i = ready(); i.cmd = AR_CMD_ARM; auto_rail_step(&r, &i, &o);
    i.cmd = AR_CMD_C2; tick(&r, &i, &o, 10, 5.0f);
    i.cmd = AR_CMD_STOP; tick(&r, &i, &o, 15, 5.0f);
    assert(r.phase == AR_STOPPED && o.duty == 0);
    fixture_init(&r); i = ready(); i.cmd = AR_CMD_ARM; auto_rail_step(&r, &i, &o);
    i.cmd = AR_CMD_C2; tick(&r, &i, &o, 10, 5.0f);
    i.cmd = AR_CMD_NONE; i.sonar_age_ms = SONAR_STALE_MS + 1u;
    tick(&r, &i, &o, 15, 5.0f);
    assert(r.phase == AR_SENSOR_PAUSE && o.duty == 0); /* stale echo stops PWM now */
    tick(&r, &i, &o, 15 + AUTO_RAIL_SENSOR_PAUSE_MS, 5.0f);
    assert(r.phase == AR_FAULT && o.duty == 0); /* persistent loss latches */
    fixture_init(&r); i = ready(); i.cmd = AR_CMD_ARM; auto_rail_step(&r, &i, &o);
    i.cmd = AR_CMD_C2; tick(&r, &i, &o, 10, 5.0f);
    i.cmd = AR_CMD_NONE; i.home_high = true; tick(&r, &i, &o, 15, 5.0f);
    assert(r.phase == (RAIL_LIMIT_CONFIGURATION == RAIL_SINGLE_FAR_LIMIT ? AR_MOVING : AR_FAULT));
    /* In SINGLE_FAR_LIMIT mode GP20 is not wired or read, so a synthetic GP20 HIGH is ignored. */
    fixture_init(&r); i = ready(); i.cmd = AR_CMD_ARM; auto_rail_step(&r, &i, &o);
    i.cmd = AR_CMD_C2; tick(&r, &i, &o, 10, 5.0f);
    i.cmd = AR_CMD_NONE; tick(&r, &i, &o, 10010, 8.0f);
    assert(r.phase == AR_FAULT && o.duty == 0); /* travel timeout */
    fixture_init(&r); i = ready(); i.sonar_cm = 16.2f; i.cmd = AR_CMD_ARM;
    auto_rail_step(&r, &i, &o); i.cmd = AR_CMD_C2; tick(&r, &i, &o, 10, 16.2f);
    i.cmd = AR_CMD_NONE; tick(&r, &i, &o, 15, 16.2f);
    assert(o.duty > 0 && o.duty <= AUTO_RAIL_START_DUTY_PCT && o.dir_level == 1); /* C3 -> C2 RIGHT */
    i.cmd = AR_CMD_STOP; tick(&r, &i, &o, 20, 16.2f);
    assert(r.phase == AR_STOPPED && o.duty == 0);
    fixture_init(&r); i = ready(); i.sonar_cm = 9.9f; i.cmd = AR_CMD_ARM;
    auto_rail_step(&r, &i, &o); i.cmd = AR_CMD_SEQUENCE; tick(&r, &i, &o, 10, 9.9f);
    i.cmd = AR_CMD_NONE; tick(&r, &i, &o, 200, 9.9f);
    tick(&r, &i, &o, 220, 9.9f); tick(&r, &i, &o, 240, 9.9f);
    tick(&r, &i, &o, 260, 9.9f);
    assert(r.phase == AR_PAUSE && r.sequence_step == 1 && o.duty == 0);
    tick(&r, &i, &o, 760, 9.9f);
    assert(r.column == 3 && r.sequence_step == 2 && r.phase == AR_MOVING);
    i.cmd = AR_CMD_STOP; tick(&r, &i, &o, 765, 9.9f);
    assert(r.phase == AR_STOPPED && r.sequence_step == 0);
    auto_rail_init(&r); i = ready(); i.sonar_cm = 2.30f;
    i.cmd = AR_CMD_HOME_REF; auto_rail_step(&r, &i, &o);
    i.cmd = AR_CMD_NONE;
    for (unsigned k = 0; k < 9; ++k) tick(&r, &i, &o, 10u + 70u * k, 2.65f);
    assert(r.phase == AR_REFUSED && !r.home_witnessed && o.duty == 0);
    assert(!strcmp(r.reason, "HOME_TOO_FEW_STABLE_ECHOES"));
    fixture_init(&r); i = ready(); i.sonar_cm = 2.30f; i.cmd = AR_CMD_ARM;
    auto_rail_step(&r, &i, &o); i.cmd = AR_CMD_FULL_SEQUENCE;
    tick(&r, &i, &o, 10, 2.30f);
    assert(r.phase == AR_MOVING && r.column == 1 && r.sequence_kind == 2);
    uint32_t t = sequence_arrive(&r, &i, &o, 10, 2.30f, 2.90f);
    tick(&r, &i, &o, t + 500, 2.90f); assert(r.column == 2);
    t = sequence_arrive(&r, &i, &o, t + 500, 2.90f, 9.90f);
    tick(&r, &i, &o, t + 500, 9.90f); assert(r.column == 3);
    t = sequence_arrive(&r, &i, &o, t + 500, 9.90f, 16.20f);
    tick(&r, &i, &o, t + 500, 16.20f); assert(r.column == 2);
    t = sequence_arrive(&r, &i, &o, t + 500, 16.20f, 9.90f);
    tick(&r, &i, &o, t + 500, 9.90f); assert(r.column == 0 && fabsf(r.target_cm - 2.30f) < 0.01f);
    t = sequence_arrive(&r, &i, &o, t + 500, 9.90f, 2.30f);
    tick(&r, &i, &o, t + 500, 2.30f);
    assert(r.phase == AR_ARRIVED && !strcmp(r.reason, "SEQUENCE_COMPLETED") && o.duty == 0);
    fixture_init(&r); i = ready(); i.sonar_cm = 9.90f; i.cmd = AR_CMD_ARM;
    auto_rail_step(&r, &i, &o); i.cmd = AR_CMD_SEQUENCE;
    tick(&r, &i, &o, 10, 9.90f);
    i.cmd = AR_CMD_NONE; tick(&r, &i, &o, 200, 9.90f);
    tick(&r, &i, &o, 220, 9.90f); tick(&r, &i, &o, 240, 9.90f);
    tick(&r, &i, &o, 260, 9.90f); assert(r.phase == AR_PAUSE);
    tick(&r, &i, &o, 760, 9.90f); assert(r.column == 3);
    t = sequence_arrive(&r, &i, &o, 760, 9.90f, 16.20f);
    tick(&r, &i, &o, t + 500, 16.20f); assert(r.column == 2);
    t = sequence_arrive(&r, &i, &o, t + 500, 16.20f, 9.90f);
    tick(&r, &i, &o, t + 500, 9.90f);
    assert(r.phase == AR_ARRIVED && !strcmp(r.reason, "SEQUENCE_COMPLETED"));
    /* An integrated request cannot count or complete at motor arrival. It waits
     * for the actuator's distinct closed-gate terminal report. */
    fixture_init(&r); i = ready(); i.sonar_cm = 9.90f; i.cmd = AR_CMD_ARM;
    auto_rail_step(&r, &i, &o); assert(r.phase == AR_ARMED);
    i.cmd = AR_CMD_SUB_C2; tick(&r, &i, &o, 10, 9.90f);
    assert(r.subsystem_mode && r.drop_pending && r.column == 2);
    i.cmd = AR_CMD_NONE; tick(&r, &i, &o, 200, 9.90f);
    tick(&r, &i, &o, 220, 9.90f); tick(&r, &i, &o, 240, 9.90f);
    tick(&r, &i, &o, 260, 9.90f);
    assert(r.phase == AR_DROP_WAIT && o.drop_request && o.drop_column == 2 && o.duty == 0);
    tick(&r, &i, &o, 1000, 9.90f);
    assert(r.phase == AR_DROP_WAIT && i.bench_counts[1] == 0);
    i.drop_seq++; i.drop_ok = true; i.bench_counts[1] = 1; /* actuator reports closure, then count */
    tick(&r, &i, &o, 6000, 9.90f);
    assert(r.phase == AR_ARRIVED && !strcmp(r.reason, "ARRIVED_AND_DROP_CLOSED_BENCH_COUNTED"));
    fixture_init(&r); i = ready(); i.sonar_cm = 9.90f; i.cmd = AR_CMD_ARM;
    auto_rail_step(&r, &i, &o); i.cmd = AR_CMD_SUB_C2; i.bench_counts[1] = 3;
    tick(&r, &i, &o, 10, 9.90f);
    assert(r.phase == AR_REFUSED && !strcmp(r.reason, "BENCH_COLUMN_FULL_FOR_ROUTE"));
    fixture_init(&r); i = ready(); i.sonar_cm = 9.90f; i.cmd = AR_CMD_ARM;
    auto_rail_step(&r, &i, &o); i.cmd = AR_CMD_SUB_C2;
    tick(&r, &i, &o, 10, 9.90f); i.cmd = AR_CMD_NONE;
    tick(&r, &i, &o, 200, 9.90f); tick(&r, &i, &o, 220, 9.90f);
    tick(&r, &i, &o, 240, 9.90f); tick(&r, &i, &o, 260, 9.90f);
    assert(r.phase == AR_DROP_WAIT);
    i.cmd = AR_CMD_STOP; tick(&r, &i, &o, 270, 9.90f);
    assert(r.phase == AR_STOPPED && o.drop_cancel && o.duty == 0);
    fixture_init(&r); i = ready(); i.sonar_cm = 5.00f; i.cmd = AR_CMD_ARM;
    auto_rail_step(&r, &i, &o); i.cmd = AR_CMD_SUB_SEQUENCE;
    tick(&r, &i, &o, 10, 5.00f);
    assert(r.sequence_kind == 3 && r.column == 2);
    t = subsystem_arrive(&r, &i, &o, 10, 5.00f, 9.90f, 2);
    tick(&r, &i, &o, t + 500, 9.90f); assert(r.column == 3);
    t = subsystem_arrive(&r, &i, &o, t + 500, 9.90f, 16.20f, 3);
    tick(&r, &i, &o, t + 500, 16.20f); assert(r.column == 2);
    t = subsystem_arrive(&r, &i, &o, t + 500, 16.20f, 9.90f, 2);
    tick(&r, &i, &o, t + 500, 9.90f);
    assert(r.phase == AR_ARRIVED && !strcmp(r.reason, "SUBSYSTEM_SEQUENCE_COMPLETED"));
    assert(i.bench_counts[1] == 2 && i.bench_counts[2] == 1);
    fixture_init(&r); i = ready(); i.sonar_cm = HOME_SONAR_CM; i.cmd = AR_CMD_ARM;
    auto_rail_step(&r, &i, &o); i.cmd = AR_CMD_SUB_FULL;
    tick(&r, &i, &o, 10, HOME_SONAR_CM);
    assert(r.sequence_kind == 4 && r.column == 1);
    t = subsystem_arrive(&r, &i, &o, 10, HOME_SONAR_CM, COLUMN1_SONAR_CM, 1);
    tick(&r, &i, &o, t + 500, COLUMN1_SONAR_CM); assert(r.column == 2);
    t = subsystem_arrive(&r, &i, &o, t + 500, COLUMN1_SONAR_CM, COLUMN2_SONAR_CM, 2);
    tick(&r, &i, &o, t + 500, COLUMN2_SONAR_CM); assert(r.column == 3);
    t = subsystem_arrive(&r, &i, &o, t + 500, COLUMN2_SONAR_CM, COLUMN3_SONAR_CM, 3);
    tick(&r, &i, &o, t + 500, COLUMN3_SONAR_CM); assert(r.column == 2);
    t = subsystem_arrive(&r, &i, &o, t + 500, COLUMN3_SONAR_CM, COLUMN2_SONAR_CM, 2);
    tick(&r, &i, &o, t + 500, COLUMN2_SONAR_CM); assert(r.column == 0 && !r.drop_pending);
    t = sequence_arrive(&r, &i, &o, t + 500, COLUMN2_SONAR_CM, HOME_SONAR_CM);
    tick(&r, &i, &o, t + 500, HOME_SONAR_CM);
    assert(r.phase == AR_ARRIVED && !strcmp(r.reason, "SUBSYSTEM_SEQUENCE_COMPLETED"));
    assert(i.bench_counts[0] == 1 && i.bench_counts[1] == 2 && i.bench_counts[2] == 1);
    /* Installed single-far-limit configuration: supervised C1/C2 leftward
     * attempts are bounded; no reverse correction, C3, DROP or HOME return. */
    fixture_init(&r); i = ready(); i.sonar_cm = HOME_SONAR_CM;
    i.end_verified = i.targets_verified = i.coast_verified = i.near_verified = false;
    i.cmd = AR_CMD_ARM; auto_rail_step(&r, &i, &o);
    assert(r.phase == AR_ARMED && r.left_only);
    i.cmd = AR_CMD_SUB_C1; tick(&r, &i, &o, 5, HOME_SONAR_CM);
    assert(r.phase == AR_REFUSED && !strcmp(r.reason, "LEFT_ONLY_C1_C2_NO_DROP_OR_RETURN"));
    i.cmd = AR_CMD_ARM; tick(&r, &i, &o, 10, HOME_SONAR_CM);
    i.cmd = AR_CMD_C1; tick(&r, &i, &o, 15, HOME_SONAR_CM);
    i.cmd = AR_CMD_NONE; tick(&r, &i, &o, 20, HOME_SONAR_CM);
    assert(r.phase == AR_APPROACHING && o.dir_level == 0 && o.duty > 0); /* HOME 2.30 -> C1 2.90 LEFT */
    tick(&r, &i, &o, 300, COLUMN1_SONAR_CM);
    tick(&r, &i, &o, 500, COLUMN1_SONAR_CM);
    tick(&r, &i, &o, 520, COLUMN1_SONAR_CM);
    tick(&r, &i, &o, 540, COLUMN1_SONAR_CM);
    tick(&r, &i, &o, 560, COLUMN1_SONAR_CM);
    assert(r.phase == AR_ARRIVED && r.left_only && !strcmp(r.reason, "ARRIVED_SUPERVISED_LEFT_ONLY_3_ECHOES"));
    i.cmd = AR_CMD_C2; tick(&r, &i, &o, 600, COLUMN1_SONAR_CM);
    i.cmd = AR_CMD_NONE; tick(&r, &i, &o, 605, COLUMN1_SONAR_CM);
    assert(o.dir_level == 0 && o.duty > 0); /* C1 -> C2 LEFT */
    tick(&r, &i, &o, 850, COLUMN2_SONAR_CM);
    tick(&r, &i, &o, 1050, COLUMN2_SONAR_CM);
    tick(&r, &i, &o, 1070, COLUMN2_SONAR_CM);
    tick(&r, &i, &o, 1090, COLUMN2_SONAR_CM);
    tick(&r, &i, &o, 1110, COLUMN2_SONAR_CM);
    assert(r.phase == AR_ARRIVED && o.duty == 0);
    i.cmd = AR_CMD_C1; tick(&r, &i, &o, 1200, COLUMN2_SONAR_CM);
    assert(r.phase == AR_REFUSED && !strcmp(r.reason, "LEFT_ONLY_REVERSE_FORBIDDEN"));
    i.cmd = AR_CMD_ARM; tick(&r, &i, &o, 1210, COLUMN2_SONAR_CM);
    i.cmd = AR_CMD_C3; tick(&r, &i, &o, 1220, COLUMN2_SONAR_CM);
    assert(r.phase == AR_REFUSED && !strcmp(r.reason, "LEFT_ONLY_C1_C2_NO_DROP_OR_RETURN"));
    fixture_init(&r); i = ready(); i.sonar_cm = HOME_SONAR_CM;
    i.end_verified = i.targets_verified = i.coast_verified = i.near_verified = false;
    i.cmd = AR_CMD_ARM; auto_rail_step(&r, &i, &o);
    i.cmd = AR_CMD_C1; tick(&r, &i, &o, 15, HOME_SONAR_CM);
    i.cmd = AR_CMD_NONE; tick(&r, &i, &o, 20, HOME_SONAR_CM);
    tick(&r, &i, &o, 300, 3.25f); tick(&r, &i, &o, 500, 3.25f);
    tick(&r, &i, &o, 520, 3.25f);
    assert(r.phase == AR_FAULT && o.duty == 0 && !strcmp(r.reason, "POSITION_UNVERIFIED_LEFT_ONLY_NO_REVERSE"));
    /* A direct C2 request must pass C1; it has no intermediate C1 stop. */
    fixture_init(&r); i = ready(); i.sonar_cm = HOME_SONAR_CM;
    i.end_verified = i.targets_verified = i.coast_verified = false;
    i.cmd = AR_CMD_ARM; auto_rail_step(&r, &i, &o);
    i.cmd = AR_CMD_C2; tick(&r, &i, &o, 10, HOME_SONAR_CM);
    i.cmd = AR_CMD_NONE; tick(&r, &i, &o, 15, HOME_SONAR_CM);
    assert(r.column == 2 && r.target_cm == COLUMN2_SONAR_CM && o.dir_level == 0 && o.duty > 0);
    tick(&r, &i, &o, 85, 2.00f); /* one near-minimum echo is not C1 or a false arrival */
    assert(r.phase == AR_MOVING && o.dir_level == 0 && o.duty > 0);
    tick(&r, &i, &o, 200, COLUMN1_SONAR_CM);
    assert(r.phase == AR_MOVING && o.dir_level == 0 && o.duty > 0);
    tick(&r, &i, &o, 400, 5.0f);
    assert(r.phase == AR_MOVING && o.dir_level == 0 && o.duty > 0);
    i.sonar_valid = false; tick(&r, &i, &o, 470, 5.0f);
    assert(r.phase == AR_SENSOR_PAUSE && o.duty == 0);
    i.sonar_valid = true; tick(&r, &i, &o, 540, 5.1f);
    tick(&r, &i, &o, 610, 5.2f);
    assert(r.phase == AR_DEADTIME && o.duty == 0);
    tick(&r, &i, &o, 970, 5.2f);
    tick(&r, &i, &o, 975, 5.2f);
    assert(r.phase == AR_MOVING && o.dir_level == 0 && o.duty > 0);
    i.sonar_valid = false; tick(&r, &i, &o, 1000, 5.2f);
    tick(&r, &i, &o, 1260, 5.2f);
    assert(r.phase == AR_FAULT && o.duty == 0 && !strcmp(r.terminal_reason, "SONAR_LOST_OR_STALE"));
    game_tests();
    puts("guarded C1/C2/C3 bands, direction, arrival, wrong-way, GP18, STOP PASS");
    return 0;
}
