/* net_defaults.c - the ONLY file that includes config/wifi_secrets.h (gitignored, optional).
 * CMake defines TEAM71_HAVE_WIFI_SECRETS=1 only when the file exists; otherwise it prints a warning and
 * the firmware is built with no compile-time credentials (WIFI_CONFIGURED=0): Wi-Fi then works only
 * after "wifi set ... / wifi save" on the console. The values are never printed or logged. */
#include "rtos_app.h"
#include "hal.h"
#include <string.h>

#if TEAM71_HAVE_WIFI_SECRETS
#include "wifi_secrets.h"
#endif

#if defined(TEAM71_WIFI_SSID) && defined(TEAM71_WIFI_PASSWORD) && defined(TEAM71_LAPTOP_IP)
#define WIFI_CONFIGURED 1
#ifndef TEAM71_LAPTOP_PORT
#define TEAM71_LAPTOP_PORT NET_DEFAULT_PORT
#endif
static const netcfg_t s_compiled = {
    .wifi_set = true, .link_mode = LINK_MODE_BOTH, .port = TEAM71_LAPTOP_PORT,
    .ssid = TEAM71_WIFI_SSID, .pass = TEAM71_WIFI_PASSWORD, .host = TEAM71_LAPTOP_IP,
};
#else
#define WIFI_CONFIGURED 0
#endif

const netcfg_t *net_compiled_cfg(void)
{
#if WIFI_CONFIGURED
    return &s_compiled;
#else
    return NULL;
#endif
}

void net_select_now(netcfg_sel_t *out)
{
    const netcfg_t *c = net_compiled_cfg();
    netcfg_select(hal_store_peek(HAL_STORE_NET), HAL_STORE_SECTOR_BYTES, c, c != NULL, out);
}
