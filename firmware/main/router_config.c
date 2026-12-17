#include "router_config.h"

#include <string.h>

#include "esp_log.h"
#include "nvs.h"
#include "sdkconfig.h"

#define CONFIG_NAMESPACE "router"
#define CONFIG_KEY "cfg"
#define CONFIG_BLOB_MAGIC 0x53335254u /* "S3RT" */
#define CONFIG_BLOB_VERSION 1u

static const char *TAG = "router_config";

/*
 * Fixed-size persisted form. Fields are copied explicitly instead of saving
 * the runtime struct so that padding and the transient "configured" flag do
 * not become part of the on-flash format.
 */
typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t reserved;
    char wan_ssid[ROUTER_SSID_MAX_BYTES + 1];
    char wan_password[ROUTER_WPA_PASSWORD_MAX_LEN + 1];
    char lan_ssid[ROUTER_SSID_MAX_BYTES + 1];
    char lan_password[ROUTER_WPA_PASSWORD_MAX_LEN + 1];
    char admin_password[ROUTER_ADMIN_PASSWORD_MAX_LEN + 1];
} router_config_blob_t;

static size_t bounded_strlen(const char *s, size_t limit)
{
    size_t n = 0;
    while (n < limit && s[n] != '\0') {
        ++n;
    }
    return n;
}

static bool field_is_terminated(const char *field, size_t field_size)
{
    return memchr(field, '\0', field_size) != NULL;
}

static bool is_printable_ascii(const char *s, size_t length)
{
    for (size_t i = 0; i < length; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20 || c > 0x7e) {
            return false;
        }
    }
    return true;
}

static bool wpa_passphrase_ok(const char *password)
{
    if (password == NULL) {
        return false;
    }
    size_t len = bounded_strlen(password, ROUTER_WPA_PASSWORD_MAX_LEN + 1);
    if (len < ROUTER_WPA_PASSWORD_MIN_LEN || len > ROUTER_WPA_PASSWORD_MAX_LEN) {
        return false;
    }
    return is_printable_ascii(password, len);
}

static bool loaded_config_valid(const router_config_t *cfg)
{
    if (!router_config_valid_ssid(cfg->wan_ssid) ||
        !router_config_valid_ssid(cfg->lan_ssid) ||
        !router_config_valid_lan_password(cfg->lan_password) ||
        !router_config_valid_admin_password(cfg->admin_password)) {
        return false;
    }
    return cfg->wan_password[0] == '\0' ||
           router_config_valid_wan_password(cfg->wan_password);
}

void router_config_set_defaults(router_config_t *cfg)
{
    if (cfg == NULL) {
        return;
    }
    memset(cfg, 0, sizeof(*cfg));
    strlcpy(cfg->lan_ssid, CONFIG_ROUTER_DEFAULT_LAN_SSID,
            sizeof(cfg->lan_ssid));
    cfg->configured = false;
}

bool router_config_valid_ssid(const char *ssid)
{
    if (ssid == NULL) {
        return false;
    }
    size_t len = bounded_strlen(ssid, ROUTER_SSID_MAX_BYTES + 1);
    if (len == 0 || len > ROUTER_SSID_MAX_BYTES) {
        return false;
    }
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)ssid[i];
        /* Allow UTF-8 text; reject C0 controls and DEL. */
        if (c < 0x20 || c == 0x7f) {
            return false;
        }
    }
    return true;
}

bool router_config_valid_wan_password(const char *password)
{
    if (password == NULL) {
        return false;
    }
    /* An empty upstream password means an open WAN network. */
    if (password[0] == '\0') {
        return true;
    }
    return wpa_passphrase_ok(password);
}

bool router_config_valid_lan_password(const char *password)
{
    if (password == NULL || password[0] == '\0') {
        return false;
    }
    return wpa_passphrase_ok(password);
}

bool router_config_valid_admin_password(const char *password)
{
    if (password == NULL) {
        return false;
    }
    size_t len = bounded_strlen(password, ROUTER_ADMIN_PASSWORD_MAX_LEN + 1);
    if (len < ROUTER_ADMIN_PASSWORD_MIN_LEN ||
        len > ROUTER_ADMIN_PASSWORD_MAX_LEN) {
        return false;
    }
    return is_printable_ascii(password, len);
}

esp_err_t router_config_load(router_config_t *cfg)
{
    if (cfg == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    router_config_set_defaults(cfg);

    nvs_handle_t handle;
    esp_err_t err = nvs_open(CONFIG_NAMESPACE, NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_open failed: %s", esp_err_to_name(err));
        return err;
    }

    router_config_blob_t blob;
    size_t blob_size = sizeof(blob);
    err = nvs_get_blob(handle, CONFIG_KEY, &blob, &blob_size);
    nvs_close(handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_get_blob failed: %s", esp_err_to_name(err));
        return err;
    }
    if (blob_size != sizeof(blob) || blob.magic != CONFIG_BLOB_MAGIC ||
        blob.version != CONFIG_BLOB_VERSION) {
        ESP_LOGW(TAG, "Stored configuration has an unknown format; using defaults");
        return ESP_OK;
    }
    if (!field_is_terminated(blob.wan_ssid, sizeof(blob.wan_ssid)) ||
        !field_is_terminated(blob.wan_password, sizeof(blob.wan_password)) ||
        !field_is_terminated(blob.lan_ssid, sizeof(blob.lan_ssid)) ||
        !field_is_terminated(blob.lan_password, sizeof(blob.lan_password)) ||
        !field_is_terminated(blob.admin_password, sizeof(blob.admin_password))) {
        ESP_LOGW(TAG, "Stored configuration is not terminated; using defaults");
        return ESP_OK;
    }

    router_config_t loaded;
    memset(&loaded, 0, sizeof(loaded));
    strlcpy(loaded.wan_ssid, blob.wan_ssid, sizeof(loaded.wan_ssid));
    strlcpy(loaded.wan_password, blob.wan_password, sizeof(loaded.wan_password));
    strlcpy(loaded.lan_ssid, blob.lan_ssid, sizeof(loaded.lan_ssid));
    strlcpy(loaded.lan_password, blob.lan_password, sizeof(loaded.lan_password));
    strlcpy(loaded.admin_password, blob.admin_password,
            sizeof(loaded.admin_password));
    loaded.configured = true;

    if (!loaded_config_valid(&loaded)) {
        ESP_LOGW(TAG, "Stored configuration failed validation; using defaults");
        return ESP_OK;
    }
    *cfg = loaded;
    return ESP_OK;
}

esp_err_t router_config_save(const router_config_t *cfg)
{
    if (cfg == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    router_config_blob_t blob;
    memset(&blob, 0, sizeof(blob));
    blob.magic = CONFIG_BLOB_MAGIC;
    blob.version = CONFIG_BLOB_VERSION;
    strlcpy(blob.wan_ssid, cfg->wan_ssid, sizeof(blob.wan_ssid));
    strlcpy(blob.wan_password, cfg->wan_password, sizeof(blob.wan_password));
    strlcpy(blob.lan_ssid, cfg->lan_ssid, sizeof(blob.lan_ssid));
    strlcpy(blob.lan_password, cfg->lan_password, sizeof(blob.lan_password));
    strlcpy(blob.admin_password, cfg->admin_password, sizeof(blob.admin_password));

    nvs_handle_t handle;
    esp_err_t err = nvs_open(CONFIG_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_open for save failed: %s", esp_err_to_name(err));
        return err;
    }
    err = nvs_set_blob(handle, CONFIG_KEY, &blob, sizeof(blob));
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Saving configuration failed: %s", esp_err_to_name(err));
    }
    return err;
}

esp_err_t router_config_factory_reset(void)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(CONFIG_NAMESPACE, NVS_READWRITE, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_open for reset failed: %s", esp_err_to_name(err));
        return err;
    }
    err = nvs_erase_key(handle, CONFIG_KEY);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        err = ESP_OK;
    }
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Clearing configuration failed: %s", esp_err_to_name(err));
    }
    return err;
}
