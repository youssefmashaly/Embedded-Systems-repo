#include "diag_output.h"

void diag_output_init(diag_output_t *o)
{ *o = (diag_output_t){0}; }
void diag_output_set_verbose(diag_output_t *o, bool verbose)
{ o->verbose = verbose; }
bool diag_output_telemetry_on(diag_output_t *o, uint32_t now_ms)
{
    bool first = !o->telemetry;
    o->telemetry = true;
    o->telemetry_renewed_ms = now_ms;
    return first;
}
void diag_output_telemetry_off(diag_output_t *o)
{ o->telemetry = false; }
void diag_output_tick(diag_output_t *o, uint32_t now_ms)
{
    if (o->telemetry && (uint32_t)(now_ms - o->telemetry_renewed_ms) > DIAG_TELEMETRY_LEASE_MS)
        o->telemetry = false;
}
