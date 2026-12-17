#include "wifi_router.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "lwip/inet.h"
#include "sdkconfig.h"

#define DHCPS_OFFER_DNS 0x02
#define RECONNECT_MAX_MS 30000u

static const char *TAG = "wifi_router";

static router_config_t s_cfg;
static esp_netif_t *s_ap_netif;
static esp_netif_t *s_sta_netif;
static esp_timer_handle_t s_retry_timer;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static wifi_router_status_t s_status;
static uint32_t s_retry_count;
static bool s_retry_pending;
static bool s_napt_enabled;

static void schedule_reconnect(void);

static void set_wan_state(wifi_router_wan_state_t state)
{
    portENTER_CRITICAL(&s_lock);
    s_status.wan_state = state;
    portEXIT_CRITICAL(&s_lock);
}

static void clear_wan_lease(void)
{
    portENTER_CRITICAL(&s_lock);
    memset(&s_status.wan_ip, 0, sizeof(s_status.wan_ip));
    memset(&s_status.wan_netmask, 0, sizeof(s_status.wan_netmask));
    memset(&s_status.wan_gateway, 0, sizeof(s_status.wan_gateway));
    memset(&s_status.wan_dns, 0, sizeof(s_status.wan_dns));
    s_status.wan_rssi = 0;
    s_status.wan_channel = 0;
    portEXIT_CRITICAL(&s_lock);
}

static void retry_timer_cb(void *arg)
{
    (void)arg;
    portENTER_CRITICAL(&s_lock);
    s_retry_pending = false;
    portEXIT_CRITICAL(&s_lock);

    if (!s_cfg.configured) {
        return;
    }

    esp_err_t err = esp_wifi_connect();
    if (err != ESP_OK) {
        /*
         * ESP_ERR_WIFI_STATE can mean "busy connecting" or "scan in
         * progress". Keep the retry chain alive instead of getting stuck
         * with no connection and no pending timer.
         */
        ESP_LOGW(TAG, "esp_wifi_connect failed: %s; will retry",
                 esp_err_to_name(err));
        schedule_reconnect();
    }
}

static uint32_t next_retry_delay_ms(void)
{
    uint32_t shift = s_retry_count < 5 ? s_retry_count : 5;
    if (s_retry_count < 5) {
        ++s_retry_count;
    }
    uint32_t delay = 1000u << shift;
    return delay > RECONNECT_MAX_MS ? RECONNECT_MAX_MS : delay;
}

static void schedule_reconnect(void)
{
    if (!s_cfg.configured || s_retry_timer == NULL) {
        return;
    }

    portENTER_CRITICAL(&s_lock);
    if (s_retry_pending) {
        portEXIT_CRITICAL(&s_lock);
        return;
    }
    s_retry_pending = true;
    portEXIT_CRITICAL(&s_lock);

    uint32_t delay_ms = next_retry_delay_ms();
    (void)esp_timer_stop(s_retry_timer);
    esp_err_t err = esp_timer_start_once(s_retry_timer,
                                         (uint64_t)delay_ms * 1000u);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not schedule WAN reconnect: %s",
                 esp_err_to_name(err));
        portENTER_CRITICAL(&s_lock);
        s_retry_pending = false;
        portEXIT_CRITICAL(&s_lock);
        return;
    }
    ESP_LOGI(TAG, "WAN retry in %" PRIu32 " ms", delay_ms);
}

static void cancel_reconnect_timer(void)
{
    if (s_retry_timer != NULL) {
        (void)esp_timer_stop(s_retry_timer);
    }
    portENTER_CRITICAL(&s_lock);
    s_retry_pending = false;
    portEXIT_CRITICAL(&s_lock);
}

static void disable_napt(void)
{
    if (s_napt_enabled) {
        esp_err_t err = esp_netif_napt_disable(s_ap_netif);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "esp_netif_napt_disable failed: %s",
                     esp_err_to_name(err));
        }
    }
    s_napt_enabled = false;
    portENTER_CRITICAL(&s_lock);
    s_status.napt_enabled = false;
    portEXIT_CRITICAL(&s_lock);
}

static void configure_ap_dns(const esp_ip4_addr_t *dns)
{
    esp_netif_dns_info_t dns_info;
    memset(&dns_info, 0, sizeof(dns_info));
    dns_info.ip.type = ESP_IPADDR_TYPE_V4;
    dns_info.ip.u_addr.ip4 = *dns;
    uint8_t offer = DHCPS_OFFER_DNS;

    esp_err_t err = esp_netif_dhcps_stop(s_ap_netif);
    if (err != ESP_OK && err != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) {
        ESP_LOGW(TAG, "Stopping AP DHCP server failed: %s", esp_err_to_name(err));
    }
    err = esp_netif_dhcps_option(s_ap_netif, ESP_NETIF_OP_SET,
                                 ESP_NETIF_DOMAIN_NAME_SERVER, &offer,
                                 sizeof(offer));
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Setting DHCP DNS option failed: %s", esp_err_to_name(err));
    }
    err = esp_netif_set_dns_info(s_ap_netif, ESP_NETIF_DNS_MAIN, &dns_info);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Setting AP DNS address failed: %s", esp_err_to_name(err));
    }
    err = esp_netif_dhcps_start(s_ap_netif);
    if (err != ESP_OK && err != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STARTED) {
        ESP_LOGW(TAG, "Restarting AP DHCP server failed: %s", esp_err_to_name(err));
    }
}

static esp_ip4_addr_t select_lan_dns(void)
{
    esp_netif_dns_info_t upstream;
    memset(&upstream, 0, sizeof(upstream));
    esp_ip4_addr_t fallback = { .addr = esp_ip4addr_aton(CONFIG_ROUTER_FALLBACK_DNS) };

    if (esp_netif_get_dns_info(s_sta_netif, ESP_NETIF_DNS_MAIN, &upstream) == ESP_OK &&
        upstream.ip.type == ESP_IPADDR_TYPE_V4 &&
        upstream.ip.u_addr.ip4.addr != 0) {
        return upstream.ip.u_addr.ip4;
    }

    ESP_LOGW(TAG, "Upstream DHCP supplied no IPv4 DNS; using fallback %s",
             CONFIG_ROUTER_FALLBACK_DNS);
    return fallback;
}

static void enable_routing(void)
{
    esp_ip4_addr_t dns = select_lan_dns();
    if (dns.addr != 0) {
        configure_ap_dns(&dns);
    } else {
        ESP_LOGE(TAG, "No usable DNS server; LAN clients may not resolve names");
    }

    portENTER_CRITICAL(&s_lock);
    s_status.wan_dns = dns;
    portEXIT_CRITICAL(&s_lock);

    esp_netif_set_default_netif(s_sta_netif);
    if (!s_napt_enabled) {
        esp_err_t err = esp_netif_napt_enable(s_ap_netif);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Could not enable NAPT on LAN interface: %s",
                     esp_err_to_name(err));
            return;
        }
        s_napt_enabled = true;
        portENTER_CRITICAL(&s_lock);
        s_status.napt_enabled = true;
        portEXIT_CRITICAL(&s_lock);
        ESP_LOGI(TAG, "NAPT enabled on the LAN interface");
    }
}

static void handle_wan_up(const ip_event_got_ip_t *event)
{
    cancel_reconnect_timer();
    s_retry_count = 0;

    wifi_ap_record_t ap_info;
    memset(&ap_info, 0, sizeof(ap_info));
    bool have_ap_info = esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK;

    portENTER_CRITICAL(&s_lock);
    s_status.wan_state = WIFI_ROUTER_WAN_CONNECTED;
    s_status.wan_ip = event->ip_info.ip;
    s_status.wan_netmask = event->ip_info.netmask;
    s_status.wan_gateway = event->ip_info.gw;
    s_status.wan_rssi = have_ap_info ? ap_info.rssi : 0;
    s_status.wan_channel = have_ap_info ? ap_info.primary : 0;
    portEXIT_CRITICAL(&s_lock);

    ESP_LOGI(TAG, "WAN connected: IP " IPSTR ", gateway " IPSTR ", DNS configured on LAN",
             IP2STR(&event->ip_info.ip), IP2STR(&event->ip_info.gw));
    esp_ip4_addr_t lan_network;
    IP4_ADDR(&lan_network, 192, 168, 77, 0);
    if ((event->ip_info.ip.addr & event->ip_info.netmask.addr) ==
        (lan_network.addr & event->ip_info.netmask.addr)) {
        ESP_LOGE(TAG, "Upstream subnet overlaps LAN 192.168.77.0/24; routing will not work. "
                 "Change the upstream router's LAN subnet.");
    }
    enable_routing();
}

static void handle_wan_down(const char *why)
{
    disable_napt();
    clear_wan_lease();
    set_wan_state(WIFI_ROUTER_WAN_CONNECTING);
    ESP_LOGW(TAG, "WAN down: %s; retry scheduled", why);
    schedule_reconnect();
}

static void wifi_event_handler(void *arg, esp_event_base_t base,
                               int32_t event_id, void *event_data)
{
    (void)arg;

    if (base == WIFI_EVENT) {
        switch (event_id) {
        case WIFI_EVENT_STA_START:
            if (s_cfg.configured) {
                set_wan_state(WIFI_ROUTER_WAN_CONNECTING);
                esp_err_t err = esp_wifi_connect();
                if (err != ESP_OK) {
                    ESP_LOGW(TAG, "Initial esp_wifi_connect failed: %s",
                             esp_err_to_name(err));
                    schedule_reconnect();
                }
            }
            break;
        case WIFI_EVENT_STA_CONNECTED:
            ESP_LOGI(TAG, "Associated with WAN AP; waiting for IPv4 lease");
            break;
        case WIFI_EVENT_STA_DISCONNECTED: {
            wifi_event_sta_disconnected_t *event = event_data;
            if (!s_cfg.configured) {
                break;
            }
            char why[48];
            snprintf(why, sizeof(why), "reason %d", event ? event->reason : -1);
            handle_wan_down(why);
            break;
        }
        case WIFI_EVENT_AP_STACONNECTED: {
            wifi_event_ap_staconnected_t *event = event_data;
            ESP_LOGI(TAG, "LAN client " MACSTR " joined (AID %d)", MAC2STR(event->mac),
                     event->aid);
            portENTER_CRITICAL(&s_lock);
            if (s_status.lan_clients < CONFIG_ROUTER_MAX_CLIENTS) {
                ++s_status.lan_clients;
            }
            portEXIT_CRITICAL(&s_lock);
            break;
        }
        case WIFI_EVENT_AP_STADISCONNECTED: {
            wifi_event_ap_stadisconnected_t *event = event_data;
            ESP_LOGI(TAG, "LAN client " MACSTR " left (reason %d)", MAC2STR(event->mac),
                     event->reason);
            portENTER_CRITICAL(&s_lock);
            if (s_status.lan_clients > 0) {
                --s_status.lan_clients;
            }
            portEXIT_CRITICAL(&s_lock);
            break;
        }
        default:
            break;
        }
    } else if (base == IP_EVENT) {
        if (event_id == IP_EVENT_STA_GOT_IP) {
            handle_wan_up((const ip_event_got_ip_t *)event_data);
        } else if (event_id == IP_EVENT_STA_LOST_IP) {
            if (s_cfg.configured) {
                disable_napt();
                clear_wan_lease();
                set_wan_state(WIFI_ROUTER_WAN_CONNECTING);
                ESP_LOGW(TAG, "Lost WAN IPv4 lease");
            }
        }
    }
}

static esp_err_t configure_ap_netif(void)
{
    esp_netif_ip_info_t ip_info;
    memset(&ip_info, 0, sizeof(ip_info));
    IP4_ADDR(&ip_info.ip, 192, 168, 77, 1);
    IP4_ADDR(&ip_info.gw, 192, 168, 77, 1);
    IP4_ADDR(&ip_info.netmask, 255, 255, 255, 0);

    esp_err_t err = esp_netif_dhcps_stop(s_ap_netif);
    if (err != ESP_OK && err != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) {
        ESP_LOGW(TAG, "Stopping default AP DHCP server: %s", esp_err_to_name(err));
    }
    err = esp_netif_set_ip_info(s_ap_netif, &ip_info);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not set LAN IPv4 address: %s", esp_err_to_name(err));
        return err;
    }
    err = esp_netif_dhcps_start(s_ap_netif);
    if (err != ESP_OK && err != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STARTED) {
        ESP_LOGE(TAG, "Could not start LAN DHCP server: %s", esp_err_to_name(err));
        return err;
    }
    return ESP_OK;
}

/*
 * Hand clients a usable resolver even before the WAN gets its DHCP lease.
 * Without this, early LAN clients could cache a blank DNS value while the
 * upstream still takes a few seconds to associate and obtain its lease.
 */
static void configure_initial_ap_dns(void)
{
    esp_ip4_addr_t fallback = { .addr = esp_ip4addr_aton(CONFIG_ROUTER_FALLBACK_DNS) };
    if (fallback.addr != 0) {
        configure_ap_dns(&fallback);
    }
}

esp_err_t wifi_router_start(const router_config_t *cfg)
{
    if (cfg == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    memset(&s_cfg, 0, sizeof(s_cfg));
    s_cfg = *cfg;
    memset(&s_status, 0, sizeof(s_status));
    strlcpy(s_status.wan_ssid, s_cfg.wan_ssid, sizeof(s_status.wan_ssid));
    s_status.wan_state = s_cfg.configured ? WIFI_ROUTER_WAN_CONNECTING
                                          : WIFI_ROUTER_WAN_DISABLED;
    s_retry_count = 0;
    s_retry_pending = false;
    s_napt_enabled = false;

    s_ap_netif = esp_netif_create_default_wifi_ap();
    s_sta_netif = esp_netif_create_default_wifi_sta();
    if (s_ap_netif == NULL || s_sta_netif == NULL) {
        ESP_LOGE(TAG, "Could not create Wi-Fi netifs");
        return ESP_ERR_NO_MEM;
    }

    esp_err_t err = configure_ap_netif();
    if (err != ESP_OK) {
        return err;
    }
    configure_initial_ap_dns();

    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&init_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_init failed: %s", esp_err_to_name(err));
        return err;
    }
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_LOST_IP, wifi_event_handler, NULL, NULL));

    const esp_timer_create_args_t timer_args = {
        .callback = retry_timer_cb,
        .arg = NULL,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "wan_retry",
        .skip_unhandled_events = false,
    };
    ESP_ERROR_CHECK(esp_timer_create(&timer_args, &s_retry_timer));

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));

    wifi_config_t ap_config;
    memset(&ap_config, 0, sizeof(ap_config));
    if (s_cfg.configured) {
        strlcpy((char *)ap_config.ap.ssid, s_cfg.lan_ssid,
                sizeof(ap_config.ap.ssid));
        ap_config.ap.ssid_len = (uint8_t)strlen(s_cfg.lan_ssid);
        strlcpy((char *)ap_config.ap.password, s_cfg.lan_password,
                sizeof(ap_config.ap.password));
        ap_config.ap.authmode = WIFI_AUTH_WPA2_PSK;
    } else {
        strlcpy((char *)ap_config.ap.ssid, CONFIG_ROUTER_SETUP_SSID,
                sizeof(ap_config.ap.ssid));
        ap_config.ap.ssid_len = (uint8_t)strlen((const char *)ap_config.ap.ssid);
        ap_config.ap.authmode = WIFI_AUTH_OPEN;
    }
    ap_config.ap.channel = 1; /* the STA's upstream channel takes priority in APSTA */
    ap_config.ap.max_connection = CONFIG_ROUTER_MAX_CLIENTS;
    ap_config.ap.pmf_cfg.capable = true;
    ap_config.ap.pmf_cfg.required = false;
    err = esp_wifi_set_config(WIFI_IF_AP, &ap_config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "AP configuration failed: %s", esp_err_to_name(err));
        return err;
    }

    if (s_cfg.configured) {
        wifi_config_t sta_config;
        memset(&sta_config, 0, sizeof(sta_config));
        strlcpy((char *)sta_config.sta.ssid, s_cfg.wan_ssid,
                sizeof(sta_config.sta.ssid));
        strlcpy((char *)sta_config.sta.password, s_cfg.wan_password,
                sizeof(sta_config.sta.password));
        sta_config.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
        sta_config.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
        sta_config.sta.failure_retry_cnt = 0;
        sta_config.sta.threshold.authmode =
            s_cfg.wan_password[0] == '\0' ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;
        sta_config.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
        err = esp_wifi_set_config(WIFI_IF_STA, &sta_config);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "WAN configuration failed: %s", esp_err_to_name(err));
            return err;
        }
    }

    ESP_ERROR_CHECK(esp_wifi_start());
    err = esp_wifi_set_country_code(CONFIG_ROUTER_WIFI_COUNTRY, true);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Country code '%s' rejected (%s); using driver default",
                 CONFIG_ROUTER_WIFI_COUNTRY, esp_err_to_name(err));
    }
    /* USB-powered box: trade a little power for lower and steadier latency. */
    (void)esp_wifi_set_ps(WIFI_PS_NONE);

    if (s_cfg.configured) {
        ESP_LOGI(TAG, "LAN AP: SSID=\"%s\", WPA2-PSK, 192.168.77.1/24, WAN target=\"%s\"",
                 s_cfg.lan_ssid, s_cfg.wan_ssid);
    } else {
        ESP_LOGI(TAG, "FIRST RUN: open setup AP \"%s\"; browse to http://192.168.77.1",
                 CONFIG_ROUTER_SETUP_SSID);
    }
    return ESP_OK;
}

void wifi_router_get_status(wifi_router_status_t *status)
{
    if (status == NULL) {
        return;
    }
    portENTER_CRITICAL(&s_lock);
    *status = s_status;
    portEXIT_CRITICAL(&s_lock);

    if (s_ap_netif != NULL) {
        uint8_t primary = 0;
        wifi_second_chan_t second;
        if (esp_wifi_get_channel(&primary, &second) == ESP_OK) {
            status->lan_channel = primary;
        }
    }
}

esp_err_t wifi_router_scan(wifi_ap_record_t **records, uint16_t *count)
{
    if (records == NULL || count == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    *records = NULL;
    *count = 0;

    wifi_scan_config_t scan_config;
    memset(&scan_config, 0, sizeof(scan_config));
    scan_config.show_hidden = false;
    scan_config.scan_type = WIFI_SCAN_TYPE_ACTIVE;

    esp_err_t err = esp_wifi_scan_start(&scan_config, true);
    if (err != ESP_OK) {
        return err;
    }

    uint16_t found = 0;
    err = esp_wifi_scan_get_ap_num(&found);
    if (err != ESP_OK) {
        (void)esp_wifi_clear_ap_list();
        return err;
    }
    if (found == 0) {
        (void)esp_wifi_clear_ap_list();
        return ESP_OK;
    }

    wifi_ap_record_t *list = calloc(found, sizeof(*list));
    if (list == NULL) {
        (void)esp_wifi_clear_ap_list();
        return ESP_ERR_NO_MEM;
    }

    uint16_t count_out = found;
    err = esp_wifi_scan_get_ap_records(&count_out, list);
    if (err != ESP_OK) {
        free(list);
        (void)esp_wifi_clear_ap_list();
        return err;
    }

    *records = list;
    *count = count_out;
    return ESP_OK;
}
