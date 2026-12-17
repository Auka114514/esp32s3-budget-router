idf_component_register(
    SRCS
        "main.c"
        "router_config.c"
        "wifi_router.c"
        "web_server.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES
        esp_event
        esp_http_server
        esp_netif
        esp_timer
        esp_wifi
        lwip
        nvs_flash
    EMBED_TXTFILES "index.html"
)
