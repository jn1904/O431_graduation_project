#include "mqtt_uplink.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "mqtt_client.h"
#include "telemetry_frame.h"

static const char *TAG = "o431_mqtt";

#define TOPIC_MAX      96
#define MQTT_OUT_BUF   4096

static esp_mqtt_client_handle_t s_client;
static volatile bool s_connected;

static char s_topic_thermal[TOPIC_MAX];
static char s_topic_env[TOPIC_MAX];
static char s_topic_status[TOPIC_MAX];
static char s_topic_ack[TOPIC_MAX];
static char s_topic_cmd[TOPIC_MAX];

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

static void publish_status(bool online)
{
    if (s_client == NULL) {
        return;
    }
    const char *msg = online ? "{\"online\":true}" : "{\"online\":false}";
    esp_mqtt_client_publish(s_client, s_topic_status, msg, 0, 1, 1);
}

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

/*
 * 极简 JSON 字段提取（只处理 "key":"value" 这种简单字符串）。
 *
 * 为什么不用 cJSON：IDF v6.1 把 json 组件移出核心了，为一个 cmd 字段引
 * 第三方组件不值当；指令格式就是 {"cmd":"reboot"}，自己解析足够。
 */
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

/* 指令：目前只做 reboot / ping，后续加新指令在这里扩展 */
static void handle_cmd(const char *data, int len)
{
    /* esp-mqtt 给的 data 不是 NUL 结尾的，先拷一份 */
    char buf[256];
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
    } else {
        publish_ack(cmd, false);
    }
}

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

int o431_mqtt_publish_frame(uint8_t type, const uint8_t *frame, size_t len)
{
    if (s_client == NULL || !s_connected) {
        return -1;
    }

    const char *topic;
    int qos;

    if (type == O431_FRAME_TYPE_THERMAL) {
        topic = s_topic_thermal;
        qos = 0; /* 热成像可丢，走 QoS0 降延迟 */
    } else if (type == O431_FRAME_TYPE_ENV) {
        topic = s_topic_env;
        qos = 1; /* 环境数据低频、要可靠 */
    } else {
        return -2;
    }

    const int mid = esp_mqtt_client_publish(s_client, topic, (const char *)frame, (int)len, qos, 0);

    return (mid < 0) ? -1 : 0;
}
