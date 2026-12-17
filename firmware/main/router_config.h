#pragma once

#include <stdbool.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ROUTER_SSID_MAX_BYTES 32
#define ROUTER_WPA_PASSWORD_MIN_LEN 8
#define ROUTER_WPA_PASSWORD_MAX_LEN 63
#define ROUTER_ADMIN_PASSWORD_MIN_LEN 8
#define ROUTER_ADMIN_PASSWORD_MAX_LEN 64
#define ROUTER_LAN_GATEWAY_IP "192.168.77.1"

/*
 * Runtime configuration. Passwords are kept in RAM while the device is
 * running and in NVS on flash; they are never part of the HTML page.
 * "configured" is runtime state and is not stored in the NVS blob.
 */
typedef struct {
    char wan_ssid[ROUTER_SSID_MAX_BYTES + 1];
    char wan_password[ROUTER_WPA_PASSWORD_MAX_LEN + 1];
    char lan_ssid[ROUTER_SSID_MAX_BYTES + 1];
    char lan_password[ROUTER_WPA_PASSWORD_MAX_LEN + 1];
    char admin_password[ROUTER_ADMIN_PASSWORD_MAX_LEN + 1];
    bool configured;
} router_config_t;

/* Fill cfg with safe factory defaults (not configured yet). */
void router_config_set_defaults(router_config_t *cfg);

/*
 * Load configuration from NVS. Missing or corrupt data is not an error:
 * cfg is left with defaults and cfg->configured == false, which starts the
 * open first-run setup AP. An unexpected NVS error is returned after cfg has
 * been reset to defaults.
 */
esp_err_t router_config_load(router_config_t *cfg);

/* Persist a fully validated configuration. */
esp_err_t router_config_save(const router_config_t *cfg);

/* Remove the stored configuration (used by "restore factory settings"). */
esp_err_t router_config_factory_reset(void);

bool router_config_valid_ssid(const char *ssid);
bool router_config_valid_wan_password(const char *password);
bool router_config_valid_lan_password(const char *password);
bool router_config_valid_admin_password(const char *password);

#ifdef __cplusplus
}
#endif
