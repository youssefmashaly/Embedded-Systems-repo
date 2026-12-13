#include "tiny_test.h"
#include "diag_output.h"

int main(int argc, char **argv)
{
    TT_BEGIN(argc, argv);
    diag_output_t o;
    diag_output_init(&o);
    CHECK(!o.verbose && !o.telemetry, "boot quiet, no machine state stream");
    diag_output_set_verbose(&o, true);
    CHECK(o.verbose && !o.telemetry, "verbose human text does not subscribe JSON");
    CHECK(diag_output_telemetry_on(&o, 100), "first telemetry subscription");
    CHECK(o.verbose && o.telemetry, "independent channels");
    diag_output_set_verbose(&o, false);
    CHECK(!o.verbose && o.telemetry, "quiet human console preserves live dashboard");
    CHECK(!diag_output_telemetry_on(&o, 2000), "renewal is not a new subscription");
    diag_output_tick(&o, 6900);
    CHECK(o.telemetry, "lease fresh before deadline");
    diag_output_tick(&o, 7001);
    CHECK(!o.telemetry, "stale subscription expires");
    CHECK(diag_output_telemetry_on(&o, UINT32_MAX - 10u), "subscription after expiry");
    diag_output_tick(&o, 20u);
    CHECK(o.telemetry, "lease age is wrap safe");
    diag_output_telemetry_off(&o);
    CHECK(!o.telemetry && !o.verbose, "disconnect/off restores quiet output");
    TT_END("diag_output");
}
