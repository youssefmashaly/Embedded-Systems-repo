/* safe_halt.h - the ONE fatal path. Forces motor PWM to 0, records the reason in the watchdog
 * scratch registers (survive a watchdog reboot, printed by Diagnostics at the next boot), then
 * halts. This is the only code allowed to touch the motor outside the motor task, because the
 * motor task itself may be the broken part (stack overflow, assert, malloc failure). */
#ifndef SAFE_HALT_H
#define SAFE_HALT_H
#include <stdint.h>

typedef enum {
    HALT_NONE = 0,
    HALT_OBJECT_CREATE = 1,     /* a queue / event group / task could not be created */
    HALT_STACK_OVERFLOW = 2,
    HALT_MALLOC_FAILED = 3,
    HALT_ASSERT = 4,
    HALT_SCHEDULER_RETURNED = 5,
} halt_code_t;

/* Before the scheduler: prints the code over USB every second forever (motor off).
 * After the scheduler started: no printing possible, interrupts off, motor off; the hardware
 * watchdog (if already enabled) reboots the board and the reason is printed after the reboot. */
void team71_safe_halt(halt_code_t code, uint32_t detail) __attribute__((noreturn));

/* Previous-boot halt record (0 if none). Read once at boot, then cleared. */
void team71_halt_record_take(uint32_t *code, uint32_t *detail);
const char *team71_halt_name(uint32_t code);
#endif
