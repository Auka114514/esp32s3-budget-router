#include <stdio.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "nvs_flash.h"
#include "router_config.h"
#include "web_server.h"
#include "wifi_router.h"

static const char *TAG = "budget_router";

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    router_config_t config;
    err = router_config_load(&config);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Could not load configuration (%s); starting in setup mode",
                 esp_err_to_name(err));
        router_config_set_defaults(&config);
    }

    ESP_LOGI(TAG, "ESP32-S3 Budget Router v1.0.0 (%s mode)",
             config.configured ? "configured" : "first-run setup");
    ESP_ERROR_CHECK(wifi_router_start(&config));
    ESP_ERROR_CHECK(web_server_start(&config));
}
