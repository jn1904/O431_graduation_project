// 运行期配置的持久化（NVS）：WiFi / 相机 WS 地址 / MQTT
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CFG_SSID_MAX   33    // 32 字符 + '\0'
#define CFG_PASS_MAX   65    // 64 字符 + '\0'
#define CFG_URI_MAX    256
#define CFG_HOST_MAX   64
#define CFG_USER_MAX   33
#define CFG_PREFIX_MAX 33

typedef struct {
    char wifi_ssid[CFG_SSID_MAX];      // WiFi
    char wifi_pass[CFG_PASS_MAX];

    char ws_uri[CFG_URI_MAX];          // 相机 JPEG：WebSocket

    char mqtt_host[CFG_HOST_MAX];      // 遥测 + 指令：MQTT
    uint16_t mqtt_port;
    char mqtt_user[CFG_USER_MAX];
    char mqtt_pass[CFG_PASS_MAX];
    char mqtt_prefix[CFG_PREFIX_MAX];
} o431_config_t;

// 编译期兜底默认值
#define O431_DEFAULT_WS_URI      "wss://test.o431.dpdns.org/api/camera/upload?token=o431-cam-token"
#define O431_DEFAULT_MQTT_HOST   "192.168.74.201"
#define O431_DEFAULT_MQTT_PORT   1884
#define O431_DEFAULT_MQTT_PREFIX "o431"

// 读配置（NVS 有就用，没有用默认值；WiFi 一律不设默认）
void config_load(o431_config_t *cfg);

// 写配置到 NVS
bool config_save(const o431_config_t *cfg);

// NVS 里是否存过非空 WiFi 名称
bool config_has_wifi(void);

// 清掉全部配置
void config_erase(void);

// 快速上电计数器（连续上电 N 次强制进配网）
int config_boot_count_inc(void);
// 上电计数清零
void config_boot_count_clear(void);

// 相机 WS / MQTT 地址合法性校验
bool config_uri_valid(const char *uri);
bool config_mqtt_host_valid(const char *host);
