#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "esp_netif.h"
#include "esp_wifi_types.h"
#include "router_config.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    WIFI_ROUTER_WAN_DISABLED = 0, /* first-run setup mode: no upstream configured */
    WIFI_ROUTER_WAN_CONNECTING,   /* associating, waiting for DHCP, or backing off */
    WIFI_ROUTER_WAN_CONNECTED,    /* got an IPv4 lease from the upstream AP */
} wifi_router_wan_state_t;

typedef struct {
    wifi_router_wan_state_t wan_state;
    char wan_ssid[ROUTER_SSID_MAX_BYTES + 1];
    esp_ip4_addr_t wan_ip;
    esp_ip4_addr_t wan_netmask;
    esp_ip4_addr_t wan_gateway;
    esp_ip4_addr_t wan_dns;
    int8_t wan_rssi;
    uint8_t wan_channel;
    uint8_t lan_channel;
    uint8_t lan_clients;
    bool napt_enabled;
} wifi_router_status_t;

/*
 * Create the AP+STA netifs, configure DHCP server, start Wi-Fi and, when
 * cfg->configured is true, begin connecting to the upstream 2.4 GHz AP.
 * The configuration is copied and must stay valid for the lifetime of the
 * call only.
 */
esp_err_t wifi_router_start(const router_config_t *cfg);

/* Thread-safe snapshot for the HTTP status page. */
void wifi_router_get_status(wifi_router_status_t *status);

/*
 * Run a blocking scan and return a heap-allocated array in *records.
 * The caller owns the array and must free() it. Scanning shares the only
 * radio with the active connection, so an upstream link may hiccup briefly.
 */
esp_err_t wifi_router_scan(wifi_ap_record_t **records, uint16_t *count);

#ifdef __cplusplus
}
#endif
