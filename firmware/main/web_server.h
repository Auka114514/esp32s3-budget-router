#pragma once

#include "esp_err.h"
#include "router_config.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Start the management UI/API on port 80. The configuration is copied. */
esp_err_t web_server_start(const router_config_t *cfg);

#ifdef __cplusplus
}
#endif
