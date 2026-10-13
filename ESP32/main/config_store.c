#include "config_store.h"

#include <string.h>

#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "o431_cfg";

#define NVS_NAMESPACE  "o431"
#define KEY_SSID       "wifi_ssid"
#define KEY_PASS       "wifi_pass"
#define KEY_URI        "ws_uri"
#define KEY_BOOT_CNT   "boot_cnt"

/* 读一个字符串键；不存在或出错时把 def 拷进 out。 */
static void load_str(nvs_handle_t h, const char *key, char *out, size_t outsz,
                     const char *def)
{
    size_t len = outsz;
    esp_err_t err = nvs_get_str(h, key, out, &len);
    if (err != ESP_OK || out[0] == '\0') {
        snprintf(out, outsz, "%s", def);
        return;
    }
    out[outsz - 1] = '\0';
}

void config_load(o431_config_t *cfg)
{
    if (cfg == NULL) {
        return;
    }
    memset(cfg, 0, sizeof(*cfg));

    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &h);
    if (err != ESP_OK) {
        /*
         * 还没配过网。WiFi 一律留空 —— 固件里不硬编码任何热点，
         * "空 SSID" 就是"未配置"的标志，app_main 会据此进配网模式。
         */
        snprintf(cfg->ws_uri, sizeof(cfg->ws_uri), "%s", O431_DEFAULT_WS_URI);
        ESP_LOGI(TAG, "尚无配置（WiFi 为空，将进入配网模式）");
        return;
    }

    /* WiFi 没有兜底默认值：没有就是空 */
    load_str(h, KEY_SSID, cfg->wifi_ssid, sizeof(cfg->wifi_ssid), "");
    load_str(h, KEY_PASS, cfg->wifi_pass, sizeof(cfg->wifi_pass), "");
    load_str(h, KEY_URI, cfg->ws_uri, sizeof(cfg->ws_uri), O431_DEFAULT_WS_URI);

    nvs_close(h);
    ESP_LOGI(TAG, "配置已加载: SSID=\"%s\" URI=%s", cfg->wifi_ssid, cfg->ws_uri);
}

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
        err = nvs_commit(h);
    }
    nvs_close(h);

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "写入 NVS 失败: %s", esp_err_to_name(err));
        return false;
    }
    ESP_LOGI(TAG, "配置已保存: SSID=\"%s\" URI=%s", cfg->wifi_ssid, cfg->ws_uri);
    return true;
}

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

void config_erase(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    nvs_erase_key(h, KEY_SSID);
    nvs_erase_key(h, KEY_PASS);
    nvs_erase_key(h, KEY_URI);
    nvs_erase_key(h, KEY_BOOT_CNT);
    nvs_commit(h);
    nvs_close(h);
    ESP_LOGW(TAG, "配置已清空（WiFi 变空，下次启动进配网）");
}

bool config_uri_valid(const char *uri)
{
    if (uri == NULL) {
        return false;
    }

    /*
     * 先认出前缀，再由前缀决定主机名的起点。
     *
     * 注意别用 uri[4] 之类的位置去猜是不是 wss —— "wss://x" 的下标是
     * w(0) s(1) s(2) :(3) /(4) /(5)，uri[4] 是 '/'，那样写会把所有 wss:// 判成非法。
     */
    const char *host;
    if (strncmp(uri, "wss://", 6) == 0) {
        host = uri + 6;
    } else if (strncmp(uri, "ws://", 5) == 0) {
        host = uri + 5;
    } else {
        return false;
    }

    /* 至少要有个主机名/地址，不能只有 "ws://" 或 "ws:///path" */
    return host[0] != '\0' && host[0] != '/';
}

int config_boot_count_inc(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) {
        return 0;
    }
    uint8_t v = 0;
    nvs_get_u8(h, KEY_BOOT_CNT, &v);
    if (v < 250) {          /* 防溢出；250 次上电早就该进配网了 */
        v++;
    }
    nvs_set_u8(h, KEY_BOOT_CNT, v);
    nvs_commit(h);
    nvs_close(h);
    return (int)v;
}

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
