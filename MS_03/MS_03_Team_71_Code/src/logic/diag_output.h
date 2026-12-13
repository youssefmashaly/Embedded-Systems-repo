#ifndef DIAG_OUTPUT_H
#define DIAG_OUTPUT_H
#include <stdbool.h>
#include <stdint.h>

/* USB CDC is shared: human periodic text and dashboard state telemetry are independent.
 * Telemetry is a short lease renewed by the laptop; a crashed bridge cannot leave a
 * later Serial Monitor flooded indefinitely. One-shot replies are never gated here. */
#define DIAG_TELEMETRY_LEASE_MS 5000u
typedef struct {
    bool verbose;
    bool telemetry;
    uint32_t telemetry_renewed_ms;
} diag_output_t;

void diag_output_init(diag_output_t *o);
void diag_output_set_verbose(diag_output_t *o, bool verbose);
bool diag_output_telemetry_on(diag_output_t *o, uint32_t now_ms); /* true if newly enabled */
void diag_output_telemetry_off(diag_output_t *o);
void diag_output_tick(diag_output_t *o, uint32_t now_ms);
#endif
