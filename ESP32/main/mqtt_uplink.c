#include "mqtt_uplink.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "mqtt_client.h"
#include "telemetry_frame.h"
#include "uart_bridge.h"

static const char *TAG = "o431_mqtt";

// 生成设备 ID：WiFi STA MAC 后 3 字节小写 hex
void o431_device_id(char out[8])
{
    uint8_t mac[6] = {0};

    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(out, 8, "%02x%02x%02x", mac[3], mac[4], mac[5]);
}

#define TOPIC_MAX      96
#define MQTT_OUT_BUF   4096

static esp_mqtt_client_handle_t s_client;
static volatile bool s_connected;

static char s_topic_thermal[TOPIC_MAX];
static char s_topic_env[TOPIC_MAX];
static char s_topic_status[TOPIC_MAX];
static char s_topic_ack[TOPIC_MAX];
static char s_topic_cmd[TOPIC_MAX];

// 按前缀 + MAC 构建各 MQTT 主题
static void build_topics(const o431_config_t *cfg)
{
    uint8_t mac[6] = {0};

    esp_read_mac(mac, ESP_MAC_WIFI_STA);

    const char *prefix = (cfg->mqtt_prefix[0] != '\0') ? cfg->mqtt_prefix : "o431";
    const char *dev = "%02x%02x%02x";

    snprintf(s_topic_thermal, sizeof(s_topic_thermal), "%s/" "%02x%02x%02x" "/thermal", prefix,
             mac[3], mac[4], mac[5]);
    snprintf(s_topic_env, sizeof(s_topic_env), "%s/" "%02x%02x%02x" "/env", prefix, mac[3],
             mac[4], mac[5]);
    snprintf(s_topic_status, sizeof(s_topic_status), "%s/" "%02x%02x%02x" "/status", prefix,
             mac[3], mac[4], mac[5]);
    snprintf(s_topic_ack, sizeof(s_topic_ack), "%s/" "%02x%02x%02x" "/ack", prefix, mac[3],
             mac[4], mac[5]);
    snprintf(s_topic_cmd, sizeof(s_topic_cmd), "%s/" "%02x%02x%02x" "/cmd", prefix, mac[3],
             mac[4], mac[5]);

    (void)dev;
}

// 发布在线/离线状态（retain）
static void publish_status(bool online)
{
    if (s_client == NULL) {
        return;
    }
    const char *msg = online ? "{\"online\":true}" : "{\"online\":false}";
    esp_mqtt_client_publish(s_client, s_topic_status, msg, 0, 1, 1);
}

// 发布指令回执 JSON
static void publish_ack(const char *cmd, bool ok)
{
    if (s_client == NULL) {
        return;
    }
    char buf[128];
    snprintf(buf, sizeof(buf), "{\"ack\":\"%s\",\"ok\":%s,\"uptimeMs\":%lld}", cmd,
             ok ? "true" : "false", (long long)(esp_timer_get_time() / 1000));
    esp_mqtt_client_publish(s_client, s_topic_ack, buf, 0, 1, 0);
}

// 极简 JSON 提取："key":"value" 字符串字段
static bool json_get_string(const char *json, const char *key, char *out, size_t outsz)
{
    char pat[48];

    snprintf(pat, sizeof(pat), "\"%s\"", key);

    const char *p = strstr(json, pat);
    if (p == NULL) {
        return false;
    }
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
        p++;
    }
    if (*p != ':') {
        return false;
    }
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
        p++;
    }
    if (*p != '"') {
        return false;
    }
    p++;

    size_t i = 0;
    while (*p != '\0' && *p != '"' && i + 1 < outsz) {
        out[i++] = *p++;
    }
    out[i] = '\0';
    return i > 0;
}

// 找到 "key": 后面的值起点（跳过空白）
static const char *json_value_ptr(const char *json, const char *key)
{
    char pat[48];

    snprintf(pat, sizeof(pat), "\"%s\"", key);

    const char *p = strstr(json, pat);
    if (p == NULL) {
        return NULL;
    }
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
        p++;
    }
    if (*p != ':') {
        return NULL;
    }
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
        p++;
    }
    return p;
}

// 提取数字字段
static bool json_get_number(const char *json, const char *key, double *out)
{
    const char *p = json_value_ptr(json, key);
    char *end = NULL;

    if (p == NULL) {
        return false;
    }
    const double v = strtod(p, &end);
    if (end == p) {
        return false;
    }
    *out = v;
    return true;
}

// 提取整数字段
static bool json_get_int(const char *json, const char *key, int32_t *out)
{
    double v = 0;

    if (!json_get_number(json, key, &v)) {
        return false;
    }
    *out = (int32_t)v;
    return true;
}

// 提取布尔字段
static bool json_get_bool(const char *json, const char *key, bool *out)
{
    const char *p = json_value_ptr(json, key);

    if (p == NULL) {
        return false;
    }
    if (strncmp(p, "true", 4) == 0) {
        *out = true;
        return true;
    }
    if (strncmp(p, "false", 5) == 0) {
        *out = false;
        return true;
    }
    if (*p == '1') {
        *out = true;
        return true;
    }
    if (*p == '0') {
        *out = false;
        return true;
    }
    return false;
}

// opcode -> 指令名字符串
static const char *opcode_name(uint8_t opcode)
{
    switch (opcode) {
    case O431_CMD_SET_BODY_TEMP:
        return "body_threshold";
    case O431_CMD_MANUAL_ALARM:
        return "manual_alarm";
    case O431_CMD_SET_TIME:
        return "set_time";
    case O431_CMD_SET_BRIGHTNESS:
        return "set_brightness";
    case O431_CMD_SET_THEME:
        return "set_theme";
    case O431_CMD_BUZZER_TEST:
        return "buzzer_test";
    case O431_CMD_SET_RATE:
        return "set_rate";
    case O431_CMD_QUERY_SETTINGS:
        return "query_settings";
    default:
        return "unknown";
    }
}

// 转发 STM32 ACK 到 MQTT ack 主题
void o431_mqtt_publish_stm32_ack(uint16_t seq, uint8_t opcode, uint8_t status,
                                 int32_t value0, int32_t value1)
{
    if (s_client == NULL) {
        return;
    }

    char buf[192];
    snprintf(buf, sizeof(buf),
             "{\"ack\":\"%s\",\"ok\":%s,\"seq\":%u,\"op\":%u,\"status\":%u,"
             "\"value0\":%ld,\"value1\":%ld}",
             opcode_name(opcode), status == O431_ACK_OK ? "true" : "false", (unsigned)seq,
             (unsigned)opcode, (unsigned)status, (long)value0, (long)value1);
    esp_mqtt_client_publish(s_client, s_topic_ack, buf, 0, 1, 0);
}

// 转发指令给 STM32；失败时补一个本地 ack
static void forward_or_ack(const char *cmd, uint8_t opcode, int32_t arg0, int32_t arg1)
{
    if (o431_bridge_send_cmd(opcode, arg0, arg1) < 0) {
        publish_ack(cmd, false);
    }
}

// 解析 apply_settings 并逐项下发
static void handle_apply_settings(const char *json)
{
    double low = 36.0;
    double high = 37.2;
    bool sent = false;

    if (json_get_number(json, "bodyTempLowC", &low) &&
        json_get_number(json, "bodyTempHighC", &high)) {
        const int32_t lo = (int32_t)(low * 100.0 + 0.5);
        const int32_t hi = (int32_t)(high * 100.0 + 0.5);

        if (lo >= 3000 && hi <= 4500 && lo < hi) {
            if (o431_bridge_send_cmd(O431_CMD_SET_BODY_TEMP, lo, hi) > 0) {
                sent = true;
            }
        }
    }

    int32_t brightness = 0;

    if (json_get_int(json, "brightness", &brightness)) {
        if (brightness < 0) {
            brightness = 0;
        }
        if (brightness > 100) {
            brightness = 100;
        }
        if (o431_bridge_send_cmd(O431_CMD_SET_BRIGHTNESS, brightness, 0) > 0) {
            sent = true;
        }
    }

    char theme[16];

    if (json_get_string(json, "theme", theme, sizeof(theme))) {
        const int32_t dark = (strcmp(theme, "dark") == 0) ? 1 : 0;

        if (o431_bridge_send_cmd(O431_CMD_SET_THEME, dark, 0) > 0) {
            sent = true;
        }
    }

    char gas_mode[16];

    if (json_get_string(json, "gasInputMode", gas_mode, sizeof(gas_mode))) {
        bool active_low = true;
        (void)json_get_bool(json, "gasDoActiveLow", &active_low);
        const int32_t do_mode = (strcmp(gas_mode, "do") == 0) ? 1 : 0;

        if (o431_bridge_send_cmd(O431_CMD_SET_GAS_MODE, do_mode,
                                 active_low ? 1 : 0) > 0) {
            sent = true;
        }
    }

    if (!sent) {
        publish_ack("apply_settings", false);
    }
}

// 处理下行指令：reboot/ping 本地执行，其余转发 STM32
static void handle_cmd(const char *data, int len)
{
    char buf[512];
    const size_t n = ((size_t)len < sizeof(buf) - 1) ? (size_t)len : sizeof(buf) - 1;

    memcpy(buf, data, n);
    buf[n] = '\0';

    char cmd[48];
    if (!json_get_string(buf, "cmd", cmd, sizeof(cmd))) {
        ESP_LOGW(TAG, "cmd 缺少 cmd 字段（%d 字节）", len);
        return;
    }

    ESP_LOGI(TAG, "收到指令: %s", cmd);

    if (strcmp(cmd, "reboot") == 0) {
        publish_ack("reboot", true);
        vTaskDelay(pdMS_TO_TICKS(300));
        esp_restart();
        return;
    }
    if (strcmp(cmd, "ping") == 0) {
        publish_ack("ping", true);
        return;
    }

    if (strcmp(cmd, "body_threshold") == 0 || strcmp(cmd, "set_body_temp") == 0) {
        double low = 36.0;
        double high = 37.2;

        (void)json_get_number(buf, "lowC", &low);
        (void)json_get_number(buf, "highC", &high);

        const int32_t lo = (int32_t)(low * 100.0 + 0.5);
        const int32_t hi = (int32_t)(high * 100.0 + 0.5);

        if (lo < 3000 || hi > 4500 || lo >= hi) {
            publish_ack(cmd, false);
            return;
        }
        forward_or_ack(cmd, O431_CMD_SET_BODY_TEMP, lo, hi);
        return;
    }

    if (strcmp(cmd, "manual_alarm") == 0) {
        bool on = true;
        int32_t seconds = 10;

        (void)json_get_bool(buf, "on", &on);
        (void)json_get_int(buf, "seconds", &seconds);
        if (seconds <= 0 || seconds > 600) {
            seconds = 10;
        }
        forward_or_ack(cmd, O431_CMD_MANUAL_ALARM, on ? 1 : 0, seconds);
        return;
    }

    if (strcmp(cmd, "set_brightness") == 0) {
        int32_t value = 95;

        (void)json_get_int(buf, "value", &value);
        if (value < 0) {
            value = 0;
        }
        if (value > 100) {
            value = 100;
        }
        forward_or_ack(cmd, O431_CMD_SET_BRIGHTNESS, value, 0);
        return;
    }

    if (strcmp(cmd, "set_theme") == 0) {
        bool dark = false;
        char theme[16];

        if (!json_get_bool(buf, "dark", &dark) &&
            json_get_string(buf, "theme", theme, sizeof(theme))) {
            dark = (strcmp(theme, "dark") == 0);
        }
        forward_or_ack(cmd, O431_CMD_SET_THEME, dark ? 1 : 0, 0);
        return;
    }

    if (strcmp(cmd, "buzzer_test") == 0) {
        int32_t seconds = 3;

        (void)json_get_int(buf, "seconds", &seconds);
        if (seconds < 0) {
            seconds = 0;
        }
        if (seconds > 60) {
            seconds = 60;
        }
        forward_or_ack(cmd, O431_CMD_BUZZER_TEST, seconds, 0);
        return;
    }

    if (strcmp(cmd, "query_settings") == 0) {
        forward_or_ack(cmd, O431_CMD_QUERY_SETTINGS, 0, 0);
        return;
    }

    if (strcmp(cmd, "apply_settings") == 0) {
        handle_apply_settings(buf);
        return;
    }

    publish_ack(cmd, false);
}

// MQTT 事件回调
static void mqtt_event_handler(void *arg, esp_event_base_t base, int32_t event_id, void *data)
{
    (void)arg;
    (void)base;

    esp_mqtt_event_handle_t ev = (esp_mqtt_event_handle_t)data;

    switch ((esp_mqtt_event_id_t)event_id) {
    case MQTT_EVENT_CONNECTED:
        s_connected = true;
        esp_mqtt_client_subscribe(s_client, s_topic_cmd, 1);
        publish_status(true);
        ESP_LOGI(TAG, "已连接 broker，订阅 %s", s_topic_cmd);
        break;

    case MQTT_EVENT_DISCONNECTED:
        s_connected = false;
        ESP_LOGW(TAG, "broker 断开，自动重连中");
        break;

    case MQTT_EVENT_DATA: {
        const size_t cmd_len = strlen(s_topic_cmd);

        if (ev->topic_len == (int)cmd_len && memcmp(ev->topic, s_topic_cmd, cmd_len) == 0) {
            handle_cmd(ev->data, ev->data_len);
        }
        break;
    }

    default:
        break;
    }
}

// 启动 MQTT 客户端并订阅 cmd 主题
void o431_mqtt_uplink_start(const o431_config_t *cfg)
{
    if (cfg == NULL) {
        return;
    }

    build_topics(cfg);

    uint8_t mac[6] = {0};
    char uri[128];
    char client_id[40];

    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(uri, sizeof(uri), "mqtt://%s:%u", cfg->mqtt_host,
             (unsigned)(cfg->mqtt_port != 0 ? cfg->mqtt_port : O431_DEFAULT_MQTT_PORT));
    snprintf(client_id, sizeof(client_id), "o431-cam-%02x%02x%02x", mac[3], mac[4], mac[5]);

    esp_mqtt_client_config_t c = {0};

    c.broker.address.uri = uri;
    c.credentials.client_id = client_id;
    if (cfg->mqtt_user[0] != '\0') {
        c.credentials.username = cfg->mqtt_user;
    }
    if (cfg->mqtt_pass[0] != '\0') {
        c.credentials.authentication.password = cfg->mqtt_pass;
    }
    c.session.keepalive = 30;
    c.session.last_will.topic = s_topic_status;
    c.session.last_will.msg = "{\"online\":false}";
    c.session.last_will.qos = 1;
    c.session.last_will.retain = 1;
    c.network.reconnect_timeout_ms = 3000;
    c.buffer.out_size = MQTT_OUT_BUF;

    s_client = esp_mqtt_client_init(&c);
    if (s_client == NULL) {
        ESP_LOGE(TAG, "mqtt 客户端创建失败，遥测/指令通道不可用");
        return;
    }

    esp_mqtt_client_register_event(s_client, ESP_EVENT_ANY_ID, mqtt_event_handler, NULL);
    esp_mqtt_client_start(s_client);

    ESP_LOGI(TAG, "MQTT 上行已启动: %s | 主题 %s/", uri,
             (cfg->mqtt_prefix[0] != '\0') ? cfg->mqtt_prefix : "o431");
}

bool o431_mqtt_connected(void)
{
    return s_connected;
}

// 按帧类型发布到 thermal（QoS0）/ env（QoS1）
int o431_mqtt_publish_frame(uint8_t type, const uint8_t *frame, size_t len)
{
    if (s_client == NULL || !s_connected) {
        return -1;
    }

    const char *topic;
    int qos;

    if (type == O431_FRAME_TYPE_THERMAL) {
        topic = s_topic_thermal;
        qos = 0;
    } else if (type == O431_FRAME_TYPE_ENV) {
        topic = s_topic_env;
        qos = 1;
    } else {
        return -2;
    }

    const int mid = esp_mqtt_client_publish(s_client, topic, (const char *)frame, (int)len, qos, 0);

    return (mid < 0) ? -1 : 0;
}
