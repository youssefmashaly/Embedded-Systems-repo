#include "rail_cal_store.h"
#include "tuning.h"
#include <assert.h>
#include <string.h>

int main(void)
{
    auto_rail_t original, loaded;
    auto_rail_init(&original);
    uint8_t bytes[RAIL_CAL_REC_SIZE];
    assert(rail_cal_store_encode(&original, 1, bytes, sizeof bytes) == 0);
    original.speed_cal[0][0] = (ar_speed_cal_t){true, 20, 0.20f, 0.02f, 8};
    original.speed_cal[0][1] = (ar_speed_cal_t){true, 35, 2.02f / 1.505f, 0.02f, 9};
    size_t n = rail_cal_store_encode(&original, 17, bytes, sizeof bytes);
    assert(n == RAIL_CAL_REC_SIZE);
    auto_rail_init(&loaded);
    uint32_t seq = 0;
    assert(rail_cal_store_decode(bytes, n, &loaded, &seq) == REC_OK);
    assert(seq == 17 && loaded.calibration_saved);
    assert(loaded.speed_cal[0][1].valid && loaded.speed_cal[0][1].duty_pct == 35);
    assert(loaded.speed_cal[0][0].valid && loaded.speed_cal[0][0].cm_per_s == 0.20f);
    assert(loaded.speed_cal[0][1].cm_per_s > 1.34f && loaded.speed_cal[0][1].cm_per_s < 1.35f);
    assert(!loaded.speed_cal[1][1].valid);
    loaded.home_witnessed = true;
    loaded.home_ref_cm = HOME_SONAR_CM;
    ar_input_t in = {0}; ar_output_t out;
    in.sonar_valid = in.link_up = in.direction_verified = true;
    in.other_motor_idle = in.actuator_safe = true;
    in.sonar_cm = HOME_SONAR_CM; in.sonar_seq = 1;
    in.cmd = AR_CMD_ARM;
    auto_rail_step(&loaded, &in, &out);
    assert(loaded.phase == AR_ARMED && loaded.left_only);
    in.cmd = AR_CMD_C2; in.now_ms = 10; in.sonar_seq = 2;
    auto_rail_step(&loaded, &in, &out);
    assert(loaded.phase == AR_MOVING && loaded.column == 2 &&
           loaded.planned_motor_on_ms > 0 && loaded.planned_motor_on_ms < MOTOR_MAX_ON_MS);
    assert(!loaded.use_approach_profile && loaded.planned_approach_ms == 0);
    bytes[40] ^= 1;
    auto_rail_init(&loaded);
    assert(rail_cal_store_decode(bytes, n, &loaded, &seq) == REC_BAD_CRC);
    assert(!loaded.speed_cal[0][1].valid);
    original.speed_cal[0][1].cm_per_s = 0.0f;
    assert(rail_cal_store_encode(&original, 18, bytes, sizeof bytes) == 0);
    return 0;
}
