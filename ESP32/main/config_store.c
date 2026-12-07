#include "config_store.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "o431_cfg";

#define NVS_NAMESPACE  "o431"
#define KEY_SSID       "wifi_ssid"
#define KEY_PASS       "wifi_pass"
#define KEY_URI        "ws_uri"
#define KEY_MQTT_HOST  "mqtt_host"
#define KEY_MQTT_PORT  "mqtt_port"
#define KEY_MQTT_USER  "mqtt_user"
#define KEY_MQTT_PASS  "mqtt_pass"
#define KEY_MQTT_PFX   "mqtt_pfx"
#define KEY_BOOT_CNT   "boot_cnt"

// 读一个字符串键；不存在或为空时用 def 兜底
static void load_str(nvs_handle_t h, const char *key, char *out, size_t outsz,
                     const char *def)
{
    size_t len = outsz;

    if (nvs_get_str(h, key, out, &len) != ESP_OK || out[0] == '\0') {
        snprintf(out, outsz, "%s", def);
        return;
    }
    out[outsz - 1] = '\0';
}

// 从 NVS 读取配置，缺失字段用默认值兜底
void config_load(o431_config_t *cfg)
{
    if (cfg == NULL) {
        return;
    }
    memset(cfg, 0, sizeof(*cfg));

    snprintf(cfg->ws_uri, sizeof(cfg->ws_uri), "%s", O431_DEFAULT_WS_URI);
    snprintf(cfg->mqtt_host, sizeof(cfg->mqtt_host), "%s", O431_DEFAULT_MQTT_HOST);
    cfg->mqtt_port = O431_DEFAULT_MQTT_PORT;
    snprintf(cfg->mqtt_prefix, sizeof(cfg->mqtt_prefix), "%s", O431_DEFAULT_MQTT_PREFIX);

    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK) {
        ESP_LOGI(TAG, "尚无配置（WiFi 为空，将进入配网模式）");
        return;
    }

    load_str(h, KEY_SSID, cfg->wifi_ssid, sizeof(cfg->wifi_ssid), "");
    load_str(h, KEY_PASS, cfg->wifi_pass, sizeof(cfg->wifi_pass), "");
    load_str(h, KEY_URI, cfg->ws_uri, sizeof(cfg->ws_uri), O431_DEFAULT_WS_URI);
    load_str(h, KEY_MQTT_HOST, cfg->mqtt_host, sizeof(cfg->mqtt_host), O431_DEFAULT_MQTT_HOST);
    load_str(h, KEY_MQTT_USER, cfg->mqtt_user, sizeof(cfg->mqtt_user), "");
    load_str(h, KEY_MQTT_PASS, cfg->mqtt_pass, sizeof(cfg->mqtt_pass), "");
    load_str(h, KEY_MQTT_PFX, cfg->mqtt_prefix, sizeof(cfg->mqtt_prefix),
             O431_DEFAULT_MQTT_PREFIX);

    uint16_t port = 0;
    if (nvs_get_u16(h, KEY_MQTT_PORT, &port) == ESP_OK && port != 0) {
        cfg->mqtt_port = port;
    }

    nvs_close(h);
    ESP_LOGI(TAG, "配置已加载: SSID=\"%s\" camera=%s mqtt=%s:%u/%s", cfg->wifi_ssid,
             cfg->ws_uri, cfg->mqtt_host, (unsigned)cfg->mqtt_port, cfg->mqtt_prefix);
}

// 写配置到 NVS
bool config_save(const o431_config_t *cfg)
{
    if (cfg == NULL) {
        return false;
    }

    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_open 失败: %s", esp_err_to_name(err));
        return false;
    }

    err = nvs_set_str(h, KEY_SSID, cfg->wifi_ssid);
    if (err == ESP_OK) {
        err = nvs_set_str(h, KEY_PASS, cfg->wifi_pass);
    }
    if (err == ESP_OK) {
        err = nvs_set_str(h, KEY_URI, cfg->ws_uri);
    }
    if (err == ESP_OK) {
        err = nvs_set_str(h, KEY_MQTT_HOST, cfg->mqtt_host);
    }
    if (err == ESP_OK) {
        err = nvs_set_u16(h, KEY_MQTT_PORT, cfg->mqtt_port);
    }
    if (err == ESP_OK) {
        err = nvs_set_str(h, KEY_MQTT_USER, cfg->mqtt_user);
    }
    if (err == ESP_OK) {
        err = nvs_set_str(h, KEY_MQTT_PASS, cfg->mqtt_pass);
    }
    if (err == ESP_OK) {
        err = nvs_set_str(h, KEY_MQTT_PFX, cfg->mqtt_prefix);
    }
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "写入 NVS 失败: %s", esp_err_to_name(err));
        return false;
    }
    ESP_LOGI(TAG, "配置已保存: SSID=\"%s\" mqtt=%s:%u", cfg->wifi_ssid, cfg->mqtt_host,
             (unsigned)cfg->mqtt_port);
    return true;
}

// NVS 里是否存过非空 WiFi 名称
bool config_has_wifi(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    char tmp[CFG_SSID_MAX];
    size_t len = sizeof(tmp);
    esp_err_t err = nvs_get_str(h, KEY_SSID, tmp, &len);
    nvs_close(h);
    return (err == ESP_OK && tmp[0] != '\0');
}

// 清掉全部配置
void config_erase(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    nvs_erase_key(h, KEY_SSID);
    nvs_erase_key(h, KEY_PASS);
    nvs_erase_key(h, KEY_URI);
    nvs_erase_key(h, KEY_MQTT_HOST);
    nvs_erase_key(h, KEY_MQTT_PORT);
    nvs_erase_key(h, KEY_MQTT_USER);
    nvs_erase_key(h, KEY_MQTT_PASS);
    nvs_erase_key(h, KEY_MQTT_PFX);
    nvs_erase_key(h, KEY_BOOT_CNT);
    nvs_commit(h);
    nvs_close(h);
    ESP_LOGW(TAG, "配置已清空（WiFi 变空，下次启动进配网）");
}

// 校验相机 WS 地址格式（ws:// 或 wss://，且带主机）
bool config_uri_valid(const char *uri)
{
    if (uri == NULL) {
        return false;
    }

    const char *host;
    if (strncmp(uri, "wss://", 6) == 0) {
        host = uri + 6;
    } else if (strncmp(uri, "ws://", 5) == 0) {
        host = uri + 5;
    } else {
        return false;
    }

    return host[0] != '\0' && host[0] != '/';
}

// 校验 MQTT 主机名（只接受主机名/IP，不接受 scheme）
bool config_mqtt_host_valid(const char *host)
{
    if (host == NULL || host[0] == '\0') {
        return false;
    }
    if (strstr(host, "://") != NULL) {
        return false;
    }
    return true;
}

// 上电计数 +1 并返回新值
int config_boot_count_inc(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) {
        return 0;
    }
    uint8_t v = 0;
    nvs_get_u8(h, KEY_BOOT_CNT, &v);
    if (v < 250) {
        v++;
    }
    nvs_set_u8(h, KEY_BOOT_CNT, v);
    nvs_commit(h);
    nvs_close(h);
    return (int)v;
}

// 上电计数清零
void config_boot_count_clear(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    uint8_t v = 0;
    if (nvs_get_u8(h, KEY_BOOT_CNT, &v) == ESP_OK && v != 0) {
        nvs_set_u8(h, KEY_BOOT_CNT, 0);
        nvs_commit(h);
        ESP_LOGI(TAG, "上电计数已清零（设备已正常运行）");
    }
    nvs_close(h);
}
