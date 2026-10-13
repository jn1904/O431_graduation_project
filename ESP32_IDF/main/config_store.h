/*
 * 运行期配置的持久化（NVS）
 *
 * 把原来写死在 main.c 里的 WiFi 和后端地址挪到这里，配网页面写进 NVS，
 * 掉电不丢。以后换网络 / 在局域网 ws:// 和公网 wss:// 之间切换，
 * 都不用再重新编译烧录。
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#define CFG_SSID_MAX  33    /* 32 字符 + '\0' */
#define CFG_PASS_MAX  65    /* 64 字符 + '\0' */
#define CFG_URI_MAX   256

typedef struct {
    char wifi_ssid[CFG_SSID_MAX];
    char wifi_pass[CFG_PASS_MAX];
    char ws_uri[CFG_URI_MAX];
} o431_config_t;

/*
 * 编译期兜底默认值。
 *
 * 这里**故意不提供 WiFi 默认值** —— 固件里不硬编码任何热点账号密码，
 * 也不保证能连上任何网络。WiFi 必须由用户通过配网页面设置一次。
 * 所以"WiFi 为空"就是"还没配过网"的标志，app_main 据此进配网模式。
 */
#define O431_DEFAULT_WS_URI     "wss://test.o431.dpdns.org/api/camera/upload?token=o431-cam-token"

/*
 * 读配置：NVS 有就用 NVS 的。
 * 没配过网时 wifi_ssid 会是空字符串（这是"没配置"的标志，不是错误）。
 */
void config_load(o431_config_t *cfg);

/* 写配置到 NVS。全部字段都会落盘。成功返回 true。 */
bool config_save(const o431_config_t *cfg);

/*
 * NVS 里是否存过非空的 WiFi 名称。
 * false 就表示还没配过网 —— app_main 会直接进配网模式，不去尝试连接。
 */
bool config_has_wifi(void);

/* 清掉全部配置，回到"未配网"状态。配网页面的"恢复默认"用。 */
void config_erase(void);

/*
 * 快速上电计数器：连续上电 N 次（每次都不到清零时限）就强制进配网。
 *
 * 这是"已经配好之后想再改配置"的唯一入口 —— 否则一旦 WiFi 连得上，
 * 就再也没办法进配网页了（配网触发条件只有"连不上 WiFi"）。
 * Tasmota / ESPHome 用的也是这个办法，不需要任何额外硬件。
 *
 * config_boot_count_inc() 自增并返回新值；config_boot_count_clear() 清零，
 * 由 app_main 在正常运行若干秒后调用。
 */
int config_boot_count_inc(void);
void config_boot_count_clear(void);

/* 简单校验后端地址，配网页保存前调用。合法返回 true。 */
bool config_uri_valid(const char *uri);
