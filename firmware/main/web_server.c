#include "web_server.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_err.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "wifi_router.h"

#define FW_VERSION "1.0.0"
#define ADMIN_HEADER "X-Admin-Password"
#define HTTP_BODY_MAX 1024
#define SCAN_MAX_RESULTS 20
#define SCAN_JSON_MAX 8192
#define STATUS_JSON_MAX 4096

extern const char index_html_start[] asm("_binary_index_html_start");
extern const char index_html_end[] asm("_binary_index_html_end");

static const char *TAG = "web_server";
static router_config_t s_cfg;
static httpd_handle_t s_server;

typedef struct {
    char *buf;
    size_t cap;
    size_t len;
    bool ok;
} jb_t;

static void jb_init(jb_t *jb, char *buf, size_t cap)
{
    jb->buf = buf;
    jb->cap = cap;
    jb->len = 0;
    jb->ok = cap > 0;
    if (jb->ok) {
        buf[0] = '\0';
    }
}

static void jb_appendf(jb_t *jb, const char *fmt, ...)
{
    if (!jb->ok) {
        return;
    }
    size_t remaining = jb->cap - jb->len;
    va_list ap;
    va_start(ap, fmt);
    int written = vsnprintf(jb->buf + jb->len, remaining, fmt, ap);
    va_end(ap);
    if (written < 0 || (size_t)written >= remaining) {
        jb->ok = false;
        return;
    }
    jb->len += (size_t)written;
}

static size_t utf8_sequence_len(const unsigned char *p)
{
    unsigned char c = p[0];
    if (c < 0x80) {
        return 1;
    }
    if (c >= 0xc2 && c <= 0xdf) {
        return (p[1] & 0xc0) == 0x80 ? 2 : 0;
    }
    if (c >= 0xe0 && c <= 0xef) {
        if ((p[1] & 0xc0) != 0x80) {
            return 0;
        }
        if ((c == 0xe0 && p[1] < 0xa0) || (c == 0xed && p[1] >= 0xa0)) {
            return 0;
        }
        return (p[2] & 0xc0) == 0x80 ? 3 : 0;
    }
    if (c >= 0xf0 && c <= 0xf4) {
        if ((p[1] & 0xc0) != 0x80 || (p[2] & 0xc0) != 0x80) {
            return 0;
        }
        if ((c == 0xf0 && p[1] < 0x90) || (c == 0xf4 && p[1] >= 0x90)) {
            return 0;
        }
        return (p[3] & 0xc0) == 0x80 ? 4 : 0;
    }
    return 0;
}

/* Append a JSON string, escaping controls and repairing invalid UTF-8. */
static void jb_json_string(jb_t *jb, const char *s)
{
    const unsigned char *p = (const unsigned char *)(s != NULL ? s : "");
    jb_appendf(jb, "\"");
    while (*p != '\0') {
        if (*p == '"' || *p == '\\') {
            jb_appendf(jb, "\\%c", *p);
            ++p;
        } else if (*p < 0x20 || *p == 0x7f) {
            jb_appendf(jb, "\\u%04x", *p);
            ++p;
        } else if (*p < 0x80) {
            jb_appendf(jb, "%c", *p);
            ++p;
        } else {
            size_t n = utf8_sequence_len(p);
            if (n == 0) {
                jb_appendf(jb, "\\ufffd");
                ++p;
            } else {
                for (size_t i = 0; i < n; ++i) {
                    jb_appendf(jb, "%c", p[i]);
                }
                p += n;
            }
        }
    }
    jb_appendf(jb, "\"");
}

static esp_err_t send_json(httpd_req_t *req, const char *status, const char *json)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, json);
}

static esp_err_t send_error(httpd_req_t *req, const char *status,
                            const char *code, const char *message)
{
    char buf[768];
    jb_t jb;
    jb_init(&jb, buf, sizeof(buf));
    jb_appendf(&jb, "{\"ok\":false,\"error\":");
    jb_json_string(&jb, code);
    jb_appendf(&jb, ",\"message\":");
    jb_json_string(&jb, message);
    jb_appendf(&jb, "}");
    if (!jb.ok) {
        return send_json(req, "500 Internal Server Error",
                         "{\"ok\":false,\"error\":\"internal\"}");
    }
    return send_json(req, status, buf);
}

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

/* Decode an application/x-www-form-urlencoded value; %00 is rejected. */
static bool url_decode(const char *src, size_t src_len, char *dst, size_t dst_size)
{
    if (dst_size == 0) {
        return false;
    }
    size_t out = 0;
    for (size_t i = 0; i < src_len; ++i) {
        unsigned char c = (unsigned char)src[i];
        if (c == '+') {
            c = ' ';
        } else if (c == '%') {
            if (i + 2 >= src_len) {
                return false;
            }
            int hi = hex_nibble(src[i + 1]);
            int lo = hex_nibble(src[i + 2]);
            if (hi < 0 || lo < 0) {
                return false;
            }
            c = (unsigned char)((hi << 4) | lo);
            i += 2;
            if (c == 0) {
                return false;
            }
        }
        if (out + 1 >= dst_size) {
            return false;
        }
        dst[out++] = (char)c;
    }
    dst[out] = '\0';
    return true;
}

static bool constant_time_equal(const char *a, const char *b)
{
    size_t la = strlen(a);
    size_t lb = strlen(b);
    size_t n = la > lb ? la : lb;
    unsigned char diff = (unsigned char)(la != lb);
    for (size_t i = 0; i < n; ++i) {
        unsigned char ca = i < la ? (unsigned char)a[i] : 0;
        unsigned char cb = i < lb ? (unsigned char)b[i] : 0;
        diff |= (unsigned char)(ca ^ cb);
    }
    return diff == 0;
}

/*
 * In setup mode (no configuration saved yet) the open setup AP is the only
 * way in, so API access is intentionally unauthenticated. Once configured,
 * the admin password must be sent URL-encoded in X-Admin-Password.
 */
static bool request_authorized(httpd_req_t *req)
{
    if (!s_cfg.configured) {
        return true;
    }
    size_t header_len = httpd_req_get_hdr_value_len(req, ADMIN_HEADER);
    if (header_len == 0 || header_len >= 256) {
        return false;
    }
    char encoded[256];
    if (httpd_req_get_hdr_value_str(req, ADMIN_HEADER, encoded, sizeof(encoded)) != ESP_OK) {
        return false;
    }
    char decoded[ROUTER_ADMIN_PASSWORD_MAX_LEN + 1];
    if (!url_decode(encoded, strlen(encoded), decoded, sizeof(decoded))) {
        return false;
    }
    return constant_time_equal(decoded, s_cfg.admin_password);
}

typedef enum {
    FORM_NOT_FOUND = 0,
    FORM_OK,
    FORM_INVALID,
} form_result_t;

static form_result_t form_get(const char *body, const char *key,
                              char *out, size_t out_size)
{
    size_t key_len = strlen(key);
    const char *p = body;
    while (*p != '\0') {
        const char *amp = strchr(p, '&');
        size_t pair_len = amp != NULL ? (size_t)(amp - p) : strlen(p);
        const char *eq = memchr(p, '=', pair_len);
        size_t name_len = eq != NULL ? (size_t)(eq - p) : pair_len;
        if (name_len == key_len && strncmp(p, key, key_len) == 0) {
            if (eq == NULL) {
                if (out_size == 0) {
                    return FORM_INVALID;
                }
                out[0] = '\0';
                return FORM_OK;
            }
            size_t value_len = pair_len - name_len - 1;
            if (!url_decode(eq + 1, value_len, out, out_size)) {
                return FORM_INVALID;
            }
            return FORM_OK;
        }
        if (amp == NULL) {
            break;
        }
        p = amp + 1;
    }
    return FORM_NOT_FOUND;
}

static esp_err_t read_request_body(httpd_req_t *req, char *buf, size_t buf_size)
{
    size_t total = req->content_len;
    if (total == 0 || total >= buf_size) {
        return ESP_ERR_INVALID_SIZE;
    }
    size_t received = 0;
    int retries = 0;
    while (received < total) {
        int n = httpd_req_recv(req, buf + received, total - received);
        if (n == HTTPD_SOCK_ERR_TIMEOUT) {
            if (++retries > 2) {
                return ESP_FAIL;
            }
            continue;
        }
        if (n <= 0) {
            return ESP_FAIL;
        }
        received += (size_t)n;
    }
    buf[received] = '\0';
    return ESP_OK;
}

static esp_err_t send_invalid_config(httpd_req_t *req, const char *message)
{
    return send_error(req, "400 Bad Request", "invalid_config", message);
}

static esp_err_t root_get(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_hdr(req, "Referrer-Policy", "no-referrer");
    httpd_resp_set_hdr(req, "X-Frame-Options", "DENY");
    httpd_resp_set_hdr(req, "Content-Security-Policy",
                       "default-src 'self'; style-src 'unsafe-inline'; "
                       "script-src 'unsafe-inline'; connect-src 'self'; "
                       "img-src 'self' data:; base-uri 'none'; form-action 'self'");
    return httpd_resp_send(req, index_html_start,
                           (ssize_t)(index_html_end - index_html_start));
}

static esp_err_t favicon_get(httpd_req_t *req)
{
    httpd_resp_set_status(req, "204 No Content");
    return httpd_resp_send(req, NULL, 0);
}

static esp_err_t api_status_get(httpd_req_t *req)
{
    if (s_cfg.configured && !request_authorized(req)) {
        return send_json(req, "200 OK",
                         "{\"ok\":true,\"setup_mode\":false,"
                         "\"auth_required\":true,\"version\":\"" FW_VERSION "\"}");
    }

    wifi_router_status_t st;
    wifi_router_get_status(&st);
    bool setup_mode = !s_cfg.configured;
    char *buf = malloc(STATUS_JSON_MAX);
    if (buf == NULL) {
        return send_error(req, "500 Internal Server Error", "out_of_memory",
                          "内存不足");
    }
    jb_t jb;
    jb_init(&jb, buf, STATUS_JSON_MAX);
    const char *wan_state = st.wan_state == WIFI_ROUTER_WAN_CONNECTED
                                ? "connected"
                                : (st.wan_state == WIFI_ROUTER_WAN_CONNECTING
                                       ? "connecting"
                                       : "disabled");
    char wan_ip[16], wan_netmask[16], wan_gateway[16], wan_dns[16];
    esp_ip4addr_ntoa(&st.wan_ip, wan_ip, sizeof(wan_ip));
    esp_ip4addr_ntoa(&st.wan_netmask, wan_netmask, sizeof(wan_netmask));
    esp_ip4addr_ntoa(&st.wan_gateway, wan_gateway, sizeof(wan_gateway));
    esp_ip4addr_ntoa(&st.wan_dns, wan_dns, sizeof(wan_dns));

    jb_appendf(&jb, "{\"ok\":true,\"version\":\"" FW_VERSION "\","
                    "\"setup_mode\":%s,\"auth_required\":false,",
               setup_mode ? "true" : "false");
    jb_appendf(&jb, "\"uptime_s\":%lld,\"heap_free\":%u,",
               (long long)(esp_timer_get_time() / 1000000),
               (unsigned)esp_get_free_heap_size());

    jb_appendf(&jb, "\"wan\":{\"state\":\"%s\",\"ssid\":", wan_state);
    jb_json_string(&jb, st.wan_ssid);
    jb_appendf(&jb, ",\"ip\":\"%s\",\"netmask\":\"%s\",\"gateway\":\"%s\","
                    "\"dns\":\"%s\",\"rssi\":%d,\"channel\":%u},",
               wan_ip, wan_netmask, wan_gateway, wan_dns, (int)st.wan_rssi,
               (unsigned)st.wan_channel);

    const char *lan_ssid = setup_mode ? CONFIG_ROUTER_SETUP_SSID : s_cfg.lan_ssid;
    jb_appendf(&jb, "\"lan\":{\"ssid\":");
    jb_json_string(&jb, lan_ssid);
    jb_appendf(&jb, ",\"ip\":\"%s\",\"channel\":%u,\"clients\":%u,"
                    "\"max_clients\":%d,\"napt\":%s},",
               ROUTER_LAN_GATEWAY_IP, (unsigned)st.lan_channel,
               (unsigned)st.lan_clients, CONFIG_ROUTER_MAX_CLIENTS,
               st.napt_enabled ? "true" : "false");

    jb_appendf(&jb, "\"config\":{\"wan_ssid\":");
    jb_json_string(&jb, s_cfg.wan_ssid);
    jb_appendf(&jb, ",\"lan_ssid\":");
    jb_json_string(&jb, s_cfg.lan_ssid);
    jb_appendf(&jb, ",\"wan_open\":%s},\"setup_ap_ssid\":",
               (s_cfg.configured && s_cfg.wan_password[0] == '\0') ? "true" : "false");
    jb_json_string(&jb, CONFIG_ROUTER_SETUP_SSID);
    jb_appendf(&jb, "}");

    esp_err_t err;
    if (!jb.ok) {
        ESP_LOGE(TAG, "Status JSON buffer overflow");
        err = send_error(req, "500 Internal Server Error", "json_overflow",
                         "状态数据过长");
    } else {
        err = send_json(req, "200 OK", buf);
    }
    free(buf);
    return err;
}

static int ap_rssi_cmp(const void *a, const void *b)
{
    const wifi_ap_record_t *ra = (const wifi_ap_record_t *)a;
    const wifi_ap_record_t *rb = (const wifi_ap_record_t *)b;
    return (int)rb->rssi - (int)ra->rssi;
}

static esp_err_t api_scan_get(httpd_req_t *req)
{
    if (!request_authorized(req)) {
        return send_error(req, "401 Unauthorized", "auth_required",
                          "管理员密码不正确");
    }

    wifi_ap_record_t *records = NULL;
    uint16_t count = 0;
    esp_err_t err = wifi_router_scan(&records, &count);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Wi-Fi scan failed: %s", esp_err_to_name(err));
        return send_error(req, "503 Service Unavailable", "scan_failed",
                          "扫描失败，请稍后重试（设备可能正在连接上游）");
    }
    if (count > 1) {
        qsort(records, count, sizeof(*records), ap_rssi_cmp);
    }

    char *buf = malloc(SCAN_JSON_MAX);
    if (buf == NULL) {
        free(records);
        return send_error(req, "500 Internal Server Error", "out_of_memory",
                          "内存不足");
    }
    jb_t jb;
    jb_init(&jb, buf, SCAN_JSON_MAX);
    jb_appendf(&jb, "{\"ok\":true,\"networks\":[");

    const char *seen[SCAN_MAX_RESULTS];
    size_t emitted = 0;
    for (uint16_t i = 0; i < count && emitted < SCAN_MAX_RESULTS; ++i) {
        const char *ssid = (const char *)records[i].ssid;
        if (ssid[0] == '\0') {
            continue;
        }
        bool duplicate = false;
        for (size_t j = 0; j < emitted; ++j) {
            if (strcmp(seen[j], ssid) == 0) {
                duplicate = true;
                break;
            }
        }
        if (duplicate) {
            continue;
        }
        seen[emitted] = ssid;
        if (emitted > 0) {
            jb_appendf(&jb, ",");
        }
        jb_appendf(&jb, "{\"ssid\":");
        jb_json_string(&jb, ssid);
        jb_appendf(&jb, ",\"rssi\":%d,\"auth\":%d,\"channel\":%u}",
                   (int)records[i].rssi, (int)records[i].authmode,
                   (unsigned)records[i].primary);
        ++emitted;
    }
    jb_appendf(&jb, "]}");

    if (!jb.ok) {
        ESP_LOGE(TAG, "Scan JSON buffer overflow");
        err = send_error(req, "500 Internal Server Error", "json_overflow",
                         "扫描结果过多");
    } else {
        err = send_json(req, "200 OK", buf);
    }
    free(buf);
    free(records);
    return err;
}

static bool final_config_valid(const router_config_t *cfg)
{
    return router_config_valid_ssid(cfg->wan_ssid) &&
           router_config_valid_ssid(cfg->lan_ssid) &&
           router_config_valid_wan_password(cfg->wan_password) &&
           router_config_valid_lan_password(cfg->lan_password) &&
           router_config_valid_admin_password(cfg->admin_password);
}

static esp_err_t api_config_post(httpd_req_t *req)
{
    if (!request_authorized(req)) {
        return send_error(req, "401 Unauthorized", "auth_required",
                          "管理员密码不正确");
    }

    char body[HTTP_BODY_MAX];
    esp_err_t err = read_request_body(req, body, sizeof(body));
    if (err == ESP_ERR_INVALID_SIZE) {
        return send_error(req, "413 Payload Too Large", "body_too_large",
                          "请求内容过长");
    }
    if (err != ESP_OK) {
        return send_error(req, "400 Bad Request", "bad_request",
                          "无法读取请求内容");
    }

    router_config_t next = s_cfg;
    char value[ROUTER_ADMIN_PASSWORD_MAX_LEN + 1];
    form_result_t r;

    r = form_get(body, "wan_ssid", value, sizeof(value));
    if (r == FORM_INVALID) {
        return send_invalid_config(req, "表单编码格式无效");
    }
    if (r != FORM_OK || !router_config_valid_ssid(value)) {
        return send_invalid_config(req, "请填写有效的上游 Wi-Fi 名称（1–32 字节）");
    }
    strlcpy(next.wan_ssid, value, sizeof(next.wan_ssid));

    r = form_get(body, "lan_ssid", value, sizeof(value));
    if (r == FORM_INVALID) {
        return send_invalid_config(req, "表单编码格式无效");
    }
    if (r != FORM_OK || !router_config_valid_ssid(value)) {
        return send_invalid_config(req, "请填写有效的下游 Wi-Fi 名称（1–32 字节）");
    }
    strlcpy(next.lan_ssid, value, sizeof(next.lan_ssid));

    char open_value[8];
    r = form_get(body, "wan_open", open_value, sizeof(open_value));
    if (r == FORM_INVALID) {
        return send_invalid_config(req, "表单编码格式无效");
    }
    bool wan_open = r == FORM_OK && strcmp(open_value, "1") == 0;

    r = form_get(body, "wan_password", value, sizeof(value));
    if (r == FORM_INVALID) {
        return send_invalid_config(req, "表单编码格式无效");
    }
    if (wan_open) {
        next.wan_password[0] = '\0';
    } else if (r == FORM_OK && value[0] != '\0') {
        if (!router_config_valid_wan_password(value) || value[0] == '\0') {
            return send_invalid_config(req, "上游密码需为 8–63 位可打印 ASCII 字符");
        }
        strlcpy(next.wan_password, value, sizeof(next.wan_password));
    } else if (!s_cfg.configured || s_cfg.wan_password[0] == '\0') {
        return send_invalid_config(req, "请填写上游 Wi-Fi 密码，或勾选“上游为开放网络”");
    }
    /* In normal mode an empty password field keeps the existing password. */

    r = form_get(body, "lan_password", value, sizeof(value));
    if (r == FORM_INVALID) {
        return send_invalid_config(req, "表单编码格式无效");
    }
    if (r == FORM_OK && value[0] != '\0') {
        if (!router_config_valid_lan_password(value)) {
            return send_invalid_config(req, "下游密码需为 8–63 位可打印 ASCII 字符");
        }
        strlcpy(next.lan_password, value, sizeof(next.lan_password));
    } else if (!s_cfg.configured) {
        return send_invalid_config(req, "请设置下游 Wi-Fi 密码（8–63 位）");
    }

    r = form_get(body, "admin_password", value, sizeof(value));
    if (r == FORM_INVALID) {
        return send_invalid_config(req, "表单编码格式无效");
    }
    if (r == FORM_OK && value[0] != '\0') {
        if (!router_config_valid_admin_password(value)) {
            return send_invalid_config(req, "管理密码需为 8–64 位可打印 ASCII 字符");
        }
        strlcpy(next.admin_password, value, sizeof(next.admin_password));
    } else if (!s_cfg.configured) {
        return send_invalid_config(req, "请设置管理密码（8–64 位）");
    }

    if (!final_config_valid(&next)) {
        return send_invalid_config(req, "配置校验失败，请检查各项内容");
    }

    err = router_config_save(&next);
    if (err != ESP_OK) {
        return send_error(req, "500 Internal Server Error", "save_failed",
                          "保存配置失败，请查看串口日志");
    }

    ESP_LOGI(TAG, "Configuration saved; restarting");
    (void)send_json(req, "200 OK",
                    "{\"ok\":true,\"message\":\"设置已保存，设备正在重启\","
                    "\"rebooting\":true}");
    vTaskDelay(pdMS_TO_TICKS(1200));
    esp_restart();
    return ESP_OK;
}

static esp_err_t api_reset_post(httpd_req_t *req)
{
    if (!request_authorized(req)) {
        return send_error(req, "401 Unauthorized", "auth_required",
                          "管理员密码不正确");
    }
    esp_err_t err = router_config_factory_reset();
    if (err != ESP_OK) {
        return send_error(req, "500 Internal Server Error", "reset_failed",
                          "恢复出厂设置失败，请查看串口日志");
    }
    ESP_LOGI(TAG, "Configuration cleared; restarting into setup mode");
    (void)send_json(req, "200 OK",
                    "{\"ok\":true,\"message\":\"已恢复出厂设置，设备正在重启\","
                    "\"rebooting\":true}");
    vTaskDelay(pdMS_TO_TICKS(1000));
    esp_restart();
    return ESP_OK;
}

esp_err_t web_server_start(const router_config_t *cfg)
{
    if (cfg == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    s_cfg = *cfg;

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = 80;
    config.stack_size = 8192;
    config.max_open_sockets = 4;
    config.lru_purge_enable = true;
    config.max_uri_handlers = 8;

    esp_err_t err = httpd_start(&s_server, &config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "httpd_start failed: %s", esp_err_to_name(err));
        return err;
    }

    static const httpd_uri_t routes[] = {
        { .uri = "/", .method = HTTP_GET, .handler = root_get },
        { .uri = "/favicon.ico", .method = HTTP_GET, .handler = favicon_get },
        { .uri = "/api/status", .method = HTTP_GET, .handler = api_status_get },
        { .uri = "/api/scan", .method = HTTP_GET, .handler = api_scan_get },
        { .uri = "/api/config", .method = HTTP_POST, .handler = api_config_post },
        { .uri = "/api/reset", .method = HTTP_POST, .handler = api_reset_post },
    };
    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); ++i) {
        err = httpd_register_uri_handler(s_server, &routes[i]);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Registering %s failed: %s", routes[i].uri,
                     esp_err_to_name(err));
            return err;
        }
    }

    ESP_LOGI(TAG, "HTTP UI listening on http://%s/", ROUTER_LAN_GATEWAY_IP);
    return ESP_OK;
}
