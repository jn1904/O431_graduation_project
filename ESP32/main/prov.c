#include "prov.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"

#include "config_store.h"
#include "dns_server.h"

static const char *TAG = "o431_prov";

/* 由 EMBED_FILES 生成的符号（见 main/CMakeLists.txt） */
extern const char prov_page_start[] asm("_binary_prov_page_html_start");
extern const char prov_page_end[] asm("_binary_prov_page_html_end");

#define PROV_AP_MAX_STA   2
#define PROV_AP_CHANNEL   1
/*
 * 没人连着配网热点多久就重启一次（毫秒）。
 * 只要还有手机连着，就永远不会超时 —— 避免用户正在填表时设备自己重启。
 */
#define PROV_IDLE_MS      (10 * 60 * 1000)
#define MAX_APS           16
#define BODY_MAX          768

static char s_ap_ssid[33];
static wifi_ap_record_t s_aps[MAX_APS];
static int s_ap_count;

/* 当前连着配网热点的手机数，用于上面那个"有人就不超时"的判断 */
static volatile int s_ap_clients = 0;

/* ------------------------------------------------------------------ */
/* 小工具                                                              */
/* ------------------------------------------------------------------ */

static void url_decode(char *s)
{
    char *o = s;
    for (char *p = s; *p != '\0'; ++p) {
        if (*p == '+') {
            *o++ = ' ';
        } else if (*p == '%' && p[1] != '\0' && p[2] != '\0') {
            int hi = (p[1] >= '0' && p[1] <= '9') ? p[1] - '0'
                   : (p[1] >= 'a' && p[1] <= 'f') ? p[1] - 'a' + 10
                   : (p[1] >= 'A' && p[1] <= 'F') ? p[1] - 'A' + 10 : -1;
            int lo = (p[2] >= '0' && p[2] <= '9') ? p[2] - '0'
                   : (p[2] >= 'a' && p[2] <= 'f') ? p[2] - 'a' + 10
                   : (p[2] >= 'A' && p[2] <= 'F') ? p[2] - 'A' + 10 : -1;
            if (hi >= 0 && lo >= 0) {
                *o++ = (char)((hi << 4) | lo);
                p += 2;
            } else {
                *o++ = *p;
            }
        } else {
            *o++ = *p;
        }
    }
    *o = '\0';
}

/*
 * 从 urlencoded 表单里取一个字段并解码。
 * 找不到返回 false 且 out 置空；字段比 outsz 长时截断并把 *truncated 置 true
 * （调用方据此给用户明确的"太长"提示，而不是拿着被截断的值去连 WiFi）。
 */
static bool form_field(const char *body, const char *key, char *out, size_t outsz,
                       bool *truncated)
{
    const size_t klen = strlen(key);
    const char *p = body;

    if (truncated != NULL) {
        *truncated = false;
    }
    if (outsz == 0) {
        return false;
    }
    out[0] = '\0';

    while (p != NULL && *p != '\0') {
        const char *amp = strchr(p, '&');
        const size_t seg = (amp != NULL) ? (size_t)(amp - p) : strlen(p);
        const char *eq = (const char *)memchr(p, '=', seg);

        if (eq != NULL && (size_t)(eq - p) == klen && strncmp(p, key, klen) == 0) {
            size_t vlen = seg - klen - 1;
            if (vlen >= outsz) {
                if (truncated != NULL) {
                    *truncated = true;
                }
                vlen = outsz - 1;
            }
            memcpy(out, eq + 1, vlen);
            out[vlen] = '\0';
            url_decode(out);
            return true;
        }
        if (amp == NULL) {
            break;
        }
        p = amp + 1;
    }
    return false;
}

/* JSON 字符串转义（SSID 里可能有引号/反斜杠/控制字符） */
static void json_escape(const char *in, char *out, size_t outsz)
{
    size_t o = 0;
    for (const char *p = in; *p != '\0' && o + 7 < outsz; ++p) {
        unsigned char c = (unsigned char)*p;
        if (c == '"' || c == '\\') {
            out[o++] = '\\';
            out[o++] = (char)c;
        } else if (c < 0x20) {
            o += (size_t)snprintf(out + o, outsz - o, "\\u%04x", c);
        } else {
            out[o++] = (char)c;
        }
    }
    out[o] = '\0';
}

/* ------------------------------------------------------------------ */
/* WiFi                                                                */
/* ------------------------------------------------------------------ */

static void prov_wifi_event(void *arg, esp_event_base_t base,
                            int32_t id, void *data)
{
    (void)arg;
    (void)base;
    if (id == WIFI_EVENT_AP_STACONNECTED) {
        wifi_event_ap_staconnected_t *e = (wifi_event_ap_staconnected_t *)data;
        if (s_ap_clients < 250) {
            s_ap_clients++;
        }
        ESP_LOGI(TAG, "手机已连接配网热点: " MACSTR "（当前 %d 台）",
                 MAC2STR(e->mac), s_ap_clients);
    } else if (id == WIFI_EVENT_AP_STADISCONNECTED) {
        wifi_event_ap_stadisconnected_t *e = (wifi_event_ap_stadisconnected_t *)data;
        if (s_ap_clients > 0) {
            s_ap_clients--;
        }
        ESP_LOGI(TAG, "手机已断开配网热点: " MACSTR " (reason=%d)（当前 %d 台）",
                 MAC2STR(e->mac), e->reason, s_ap_clients);
    }
}

static void build_ap_ssid(void)
{
    uint8_t mac[6] = {0};
    if (esp_wifi_get_mac(WIFI_IF_AP, mac) != ESP_OK) {
        snprintf(s_ap_ssid, sizeof(s_ap_ssid), "O431-CAM-Setup");
        return;
    }
    /* 带 MAC 后缀，多个相机同时配网时不会重名 */
    snprintf(s_ap_ssid, sizeof(s_ap_ssid), "O431-CAM-%02X%02X", mac[4], mac[5]);
}

static void scan_aps(void)
{
    s_ap_count = 0;

    wifi_scan_config_t sc = {0};
    sc.show_hidden = false;

    esp_err_t err = esp_wifi_scan_start(&sc, true /* 阻塞直到扫完 */);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "扫描失败: %s", esp_err_to_name(err));
        return;
    }

    uint16_t n = MAX_APS;
    if (esp_wifi_scan_get_ap_records(&n, s_aps) != ESP_OK) {
        ESP_LOGW(TAG, "取扫描结果失败");
        return;
    }
    esp_wifi_clear_ap_list();   /* 释放 WiFi 驱动内部持有的列表 */
    s_ap_count = (int)n;
    ESP_LOGI(TAG, "扫描到 %d 个热点", s_ap_count);
}

static void prov_wifi_start_ap(void)
{
    build_ap_ssid();

    wifi_config_t ap = {0};
    /* ap.ssid 是 32 字节定长且不要求 NUL 结尾，长度由 ssid_len 给出。
       这里不能用 snprintf：目标 32 字节而源最长 33 字节，会被 -Wformat-truncation 拦下。 */
    size_t n = strlen(s_ap_ssid);
    if (n > sizeof(ap.ap.ssid)) {
        n = sizeof(ap.ap.ssid);
    }
    memcpy(ap.ap.ssid, s_ap_ssid, n);
    ap.ap.ssid_len = (uint8_t)n;
    ap.ap.channel = PROV_AP_CHANNEL;
    ap.ap.max_connection = PROV_AP_MAX_STA;
    ap.ap.authmode = WIFI_AUTH_OPEN;   /* 开放热点：配网期短，图方便 */
    ap.ap.pmf_cfg.required = false;

    /* APSTA：用 AP 提供配网页，同时保留 STA 接口以便扫描周边热点 */
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_wifi_stop());   /* 可能是从 STA 模式过来的 */
    vTaskDelay(pdMS_TO_TICKS(100));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap));
    ESP_ERROR_CHECK(esp_wifi_start());

    esp_netif_ip_info_t ip;
    if (esp_netif_get_ip_info(esp_netif_get_handle_from_ifkey("WIFI_AP_DEF"), &ip) == ESP_OK) {
        ESP_LOGI(TAG, "配网热点已开启: SSID=\"%s\"  打开 http://" IPSTR,
                 s_ap_ssid, IP2STR(&ip.ip));
    }
}

/* DHCP Option 114：告诉手机"这里有 captive portal，去这个地址"。 */
static void set_captiveportal_uri(void)
{
    esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
    if (netif == NULL) {
        return;
    }
    esp_netif_ip_info_t ip;
    if (esp_netif_get_ip_info(netif, &ip) != ESP_OK) {
        return;
    }

    static char uri[32];
    snprintf(uri, sizeof(uri), "http://" IPSTR, IP2STR(&ip.ip));

    esp_netif_dhcps_stop(netif);
    esp_err_t err = esp_netif_dhcps_option(netif, ESP_NETIF_OP_SET,
                                           ESP_NETIF_CAPTIVEPORTAL_URI,
                                           uri, strlen(uri));
    esp_netif_dhcps_start(netif);

    ESP_LOGI(TAG, "DHCP Option 114 -> %s (%s)", uri, esp_err_to_name(err));
}

/* ------------------------------------------------------------------ */
/* HTTP 处理                                                           */
/* ------------------------------------------------------------------ */

static esp_err_t h_root(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, prov_page_start,
                           (ssize_t)(prov_page_end - prov_page_start));
}

/* 当前配置（不回传密码，只说明有没有存过） */
static esp_err_t h_cfg(httpd_req_t *req)
{
    o431_config_t cfg;
    config_load(&cfg);

    char ssid[CFG_SSID_MAX * 6];
    char uri[CFG_URI_MAX * 2];
    char mqtt_host[CFG_HOST_MAX * 2];
    char mqtt_user[CFG_USER_MAX * 2];
    char mqtt_prefix[CFG_PREFIX_MAX * 2];
    json_escape(cfg.wifi_ssid, ssid, sizeof(ssid));
    json_escape(cfg.ws_uri, uri, sizeof(uri));
    json_escape(cfg.mqtt_host, mqtt_host, sizeof(mqtt_host));
    json_escape(cfg.mqtt_user, mqtt_user, sizeof(mqtt_user));
    json_escape(cfg.mqtt_prefix, mqtt_prefix, sizeof(mqtt_prefix));

    static char buf[2048];
    snprintf(buf, sizeof(buf),
             "{\"ssid\":\"%s\",\"uri\":\"%s\",\"has_pass\":%s,"
             "\"mqtt_host\":\"%s\",\"mqtt_port\":%u,\"mqtt_user\":\"%s\","
             "\"has_mqtt_pass\":%s,\"mqtt_prefix\":\"%s\"}",
             ssid, uri, cfg.wifi_pass[0] ? "true" : "false", mqtt_host,
             (unsigned)cfg.mqtt_port, mqtt_user, cfg.mqtt_pass[0] ? "true" : "false",
             mqtt_prefix);

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, buf, HTTPD_RESP_USE_STRLEN);
}

/* 周边热点列表（用启动时缓存的结果，见 h_scan 里的说明） */
static esp_err_t send_scan_json(httpd_req_t *req)
{
    static char buf[2048];
    size_t o = 0;

    o += (size_t)snprintf(buf + o, sizeof(buf) - o, "{\"aps\":[");
    for (int i = 0; i < s_ap_count && o + 96 < sizeof(buf); ++i) {
        char ssid[33 * 6];
        json_escape((const char *)s_aps[i].ssid, ssid, sizeof(ssid));
        o += (size_t)snprintf(buf + o, sizeof(buf) - o,
                              "%s{\"ssid\":\"%s\",\"rssi\":%d,\"open\":%s}",
                              (i > 0) ? "," : "", ssid, s_aps[i].rssi,
                              (s_aps[i].authmode == WIFI_AUTH_OPEN) ? "true" : "false");
    }
    snprintf(buf + o, sizeof(buf) - o, "]}");

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, buf, HTTPD_RESP_USE_STRLEN);
}

/*
 * 扫描会短暂占用射频，正在连着配网热点的手机可能卡一下，
 * 所以页面加载时用的是启动前就扫好的缓存，只有用户主动点"重新扫描"才真扫。
 */
static esp_err_t h_scan(httpd_req_t *req)
{
    return send_scan_json(req);
}

static esp_err_t h_rescan(httpd_req_t *req)
{
    scan_aps();
    return send_scan_json(req);
}

static esp_err_t h_save(httpd_req_t *req)
{
    char body[BODY_MAX];
    int total = req->content_len;
    if (total <= 0 || total >= (int)sizeof(body)) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad length");
        return ESP_OK;
    }

    int got = 0;
    while (got < total) {
        int r = httpd_req_recv(req, body + got, (size_t)(total - got));
        if (r <= 0) {
            if (r == HTTPD_SOCK_ERR_TIMEOUT) {
                continue;
            }
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "recv failed");
            return ESP_OK;
        }
        got += r;
    }
    body[got] = '\0';

    /* 先完整继承旧配置：表单里留空的字段保持原值 */
    o431_config_t cfg;
    config_load(&cfg);

    /*
     * 每个字段解析进与目标等长的缓冲，是否被截断由 truncated 标志明确告知，
     * 不依赖 snprintf 的静默截断（那样用户会拿着一个错的不完整 SSID 去连）。
     */
    char v_ssid[CFG_SSID_MAX];
    char v_pass[CFG_PASS_MAX];
    char v_uri[CFG_URI_MAX];
    char v_mqtt_host[CFG_HOST_MAX];
    char v_mqtt_port[8];
    char v_mqtt_user[CFG_USER_MAX];
    char v_mqtt_pass[CFG_PASS_MAX];
    char v_mqtt_prefix[CFG_PREFIX_MAX];
    bool trunc = false;
    const char *err = NULL;

    if (form_field(body, "ssid", v_ssid, sizeof(v_ssid), &trunc) && v_ssid[0] != '\0') {
        if (trunc) {
            err = "WiFi 名称太长（最多 32 个字符）";
        } else {
            strlcpy(cfg.wifi_ssid, v_ssid, sizeof(cfg.wifi_ssid));
        }
    }
    /* 密码留空表示"不修改"，方便只换后端地址时不用重打密码 */
    if (err == NULL &&
        form_field(body, "pass", v_pass, sizeof(v_pass), &trunc) && v_pass[0] != '\0') {
        if (trunc) {
            err = "WiFi 密码太长（最多 64 个字符）";
        } else {
            strlcpy(cfg.wifi_pass, v_pass, sizeof(cfg.wifi_pass));
        }
    }
    if (err == NULL &&
        form_field(body, "uri", v_uri, sizeof(v_uri), &trunc) && v_uri[0] != '\0') {
        if (trunc) {
            err = "后端地址太长";
        } else {
            strlcpy(cfg.ws_uri, v_uri, sizeof(cfg.ws_uri));
        }
    }
    /* ---- MQTT：遥测 / 指令通道 ---- */
    if (err == NULL &&
        form_field(body, "mqtt_host", v_mqtt_host, sizeof(v_mqtt_host), &trunc) &&
        v_mqtt_host[0] != '\0') {
        if (trunc) {
            err = "MQTT 主机名太长";
        } else {
            strlcpy(cfg.mqtt_host, v_mqtt_host, sizeof(cfg.mqtt_host));
        }
    }
    if (err == NULL &&
        form_field(body, "mqtt_port", v_mqtt_port, sizeof(v_mqtt_port), &trunc) &&
        v_mqtt_port[0] != '\0') {
        const int port = atoi(v_mqtt_port);
        if (port < 1 || port > 65535) {
            err = "MQTT 端口不合法（1~65535）";
        } else {
            cfg.mqtt_port = (uint16_t)port;
        }
    }
    if (err == NULL &&
        form_field(body, "mqtt_user", v_mqtt_user, sizeof(v_mqtt_user), &trunc)) {
        if (trunc) {
            err = "MQTT 用户名太长";
        } else {
            strlcpy(cfg.mqtt_user, v_mqtt_user, sizeof(cfg.mqtt_user));
        }
    }
    /* 密码留空 = 不修改（和 WiFi 密码一致） */
    if (err == NULL &&
        form_field(body, "mqtt_pass", v_mqtt_pass, sizeof(v_mqtt_pass), &trunc) &&
        v_mqtt_pass[0] != '\0') {
        if (trunc) {
            err = "MQTT 密码太长";
        } else {
            strlcpy(cfg.mqtt_pass, v_mqtt_pass, sizeof(cfg.mqtt_pass));
        }
    }
    if (err == NULL &&
        form_field(body, "mqtt_prefix", v_mqtt_prefix, sizeof(v_mqtt_prefix), &trunc) &&
        v_mqtt_prefix[0] != '\0') {
        if (trunc) {
            err = "MQTT 主题前缀太长";
        } else {
            strlcpy(cfg.mqtt_prefix, v_mqtt_prefix, sizeof(cfg.mqtt_prefix));
        }
    }

    if (err == NULL) {
        if (cfg.wifi_ssid[0] == '\0') {
            err = "WiFi 名称不能为空";
        } else if (!config_uri_valid(cfg.ws_uri)) {
            err = "后端地址必须以 ws:// 或 wss:// 开头";
        } else if (!config_mqtt_host_valid(cfg.mqtt_host)) {
            err = "MQTT 主机名不能为空，也不要带 mqtt://";
        }
    }

    if (err != NULL) {
        char j[192];
        snprintf(j, sizeof(j), "{\"ok\":false,\"err\":\"%.120s\"}", err);
        httpd_resp_set_status(req, "400 Bad Request");
        httpd_resp_set_type(req, "application/json");
        httpd_resp_send(req, j, HTTPD_RESP_USE_STRLEN);
        return ESP_OK;
    }

    bool ok = config_save(&cfg);

    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, ok ? "{\"ok\":true}" : "{\"ok\":false,\"err\":\"写入 NVS 失败\"}",
                    HTTPD_RESP_USE_STRLEN);

    if (ok) {
        ESP_LOGW(TAG, "配置已保存，2 秒后重启进入推流模式");
        vTaskDelay(pdMS_TO_TICKS(2000));   /* 留时间让浏览器收到响应 */
        esp_restart();
    }
    return ESP_OK;
}

/* 恢复出厂设置（清 NVS 后重启，会再次进入配网） */
static esp_err_t h_reset(httpd_req_t *req)
{
    config_erase();
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, "{\"ok\":true}", HTTPD_RESP_USE_STRLEN);
    vTaskDelay(pdMS_TO_TICKS(1000));
    esp_restart();
    return ESP_OK;
}

/* 其它任何路径 -> 回配网页（captive portal 的关键：让手机判定为门户页） */
static esp_err_t h_404(httpd_req_t *req, httpd_err_code_t err)
{
    (void)err;
    httpd_resp_set_status(req, "303 See Other");
    httpd_resp_set_hdr(req, "Location", "/");
    /* iOS 要求 302/303 响应里带内容才认作 captive portal */
    httpd_resp_send(req, "Redirect to captive portal", HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

static httpd_handle_t start_webserver(void)
{
    httpd_handle_t server = NULL;
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.max_open_sockets = 7;
    config.lru_purge_enable = true;
    config.stack_size = 8192;   /* 默认 4096，构 JSON + 解析表单有点紧 */

    if (httpd_start(&server, &config) != ESP_OK) {
        return NULL;
    }

    static const httpd_uri_t uris[] = {
        {.uri = "/",        .method = HTTP_GET,  .handler = h_root},
        {.uri = "/cfg",     .method = HTTP_GET,  .handler = h_cfg},
        {.uri = "/scan",    .method = HTTP_GET,  .handler = h_scan},
        {.uri = "/rescan",  .method = HTTP_GET,  .handler = h_rescan},
        {.uri = "/save",    .method = HTTP_POST, .handler = h_save},
        {.uri = "/reset",   .method = HTTP_POST, .handler = h_reset},
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); ++i) {
        httpd_register_uri_handler(server, &uris[i]);
    }
    httpd_register_err_handler(server, HTTPD_404_NOT_FOUND, h_404);
    return server;
}

/* ------------------------------------------------------------------ */
/* 入口                                                                */
/* ------------------------------------------------------------------ */

/*
 * 自检：设备把自己当客户端，访问一遍刚起来的配网页。
 * 便携机没有无线网卡、连不上设备热点时用它验证 HTTP 服务和嵌入页面。
 * 正常固件保持 0。
 */
#define PROV_SELFTEST 0

#if PROV_SELFTEST
#include "esp_http_client.h"

/* 模拟浏览器的 application/x-www-form-urlencoded 编码 */
static void selftest_urlenc(const char *in, char *out, size_t outsz)
{
    static const char *hex = "0123456789ABCDEF";
    size_t o = 0;
    for (const char *p = in; *p != '\0' && o + 4 < outsz; ++p) {
        unsigned char c = (unsigned char)*p;
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out[o++] = (char)c;
        } else {
            out[o++] = '%';
            out[o++] = hex[c >> 4];
            out[o++] = hex[c & 15];
        }
    }
    out[o] = '\0';
}

static int selftest_post(const char *path, const char *body, char *out, size_t outsz)
{
    char url[64];
    snprintf(url, sizeof(url), "http://192.168.4.1%s", path);

    esp_http_client_config_t c = {0};
    c.url = url;
    c.timeout_ms = 8000;
    c.disable_auto_redirect = true;

    esp_http_client_handle_t h = esp_http_client_init(&c);
    esp_http_client_set_method(h, HTTP_METHOD_POST);
    esp_http_client_set_header(h, "Content-Type", "application/x-www-form-urlencoded");

    const int len = (int)strlen(body);
    int status = -1;
    if (esp_http_client_open(h, len) == ESP_OK) {
        if (esp_http_client_write(h, body, len) == len &&
            esp_http_client_fetch_headers(h) >= 0) {
            status = esp_http_client_get_status_code(h);
            int r = esp_http_client_read(h, out, (int)outsz - 1);
            out[(r > 0) ? r : 0] = '\0';
        }
        esp_http_client_close(h);
    }
    esp_http_client_cleanup(h);
    return status;
}

static void prov_selftest(void)
{
    /* ---- 1) GET 各端点 ---- */
    static const char *paths[] = {"/", "/cfg", "/scan", "/nope"};
    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); ++i) {
        char url[64];
        snprintf(url, sizeof(url), "http://192.168.4.1%s", paths[i]);

        esp_http_client_config_t c = {0};
        c.url = url;
        c.timeout_ms = 5000;
        c.disable_auto_redirect = true;   /* 想看到 303 本身 */

        esp_http_client_handle_t h = esp_http_client_init(&c);
        if (esp_http_client_open(h, 0) != ESP_OK) {
            ESP_LOGE(TAG, "[自检] %-6s 连接失败", paths[i]);
            esp_http_client_cleanup(h);
            continue;
        }
        esp_http_client_fetch_headers(h);
        int status = esp_http_client_get_status_code(h);

        char body[160] = {0};
        int r = esp_http_client_read(h, body, sizeof(body) - 1);
        if (r < 0) {
            r = 0;
        }
        body[r] = '\0';
        for (int k = 0; k < r; ++k) {
            if (body[k] == '\n' || body[k] == '\r') {
                body[k] = ' ';
            }
        }
        ESP_LOGI(TAG, "[自检] GET %-6s -> HTTP %d, 收到 %d 字节 | %.70s",
                 paths[i], status, r, body);
        esp_http_client_close(h);
        esp_http_client_cleanup(h);
    }

    /*
     * ---- 2) uri 校验的单元检查 ----
     * 上一版自检只测了 GET，把"wss:// 被判非法"这个 bug 漏过去了，
     * 所以这里把边界情况直接列出来打日志。
     */
    static const struct { const char *u; bool want; } cases[] = {
        {"wss://test.o431.dpdns.org/api/camera/upload?token=o431-cam-token", true},
        {"ws://192.168.1.10:5555/api/camera/upload?token=x", true},
        {"wss://", false},
        {"ws:///path", false},
        {"http://example.com", false},
        {"", false},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        bool got = config_uri_valid(cases[i].u);
        ESP_LOGI(TAG, "[自检] uri_valid(\"%.45s\") = %d 期望 %d  %s",
                 cases[i].u, (int)got, (int)cases[i].want,
                 (got == cases[i].want) ? "OK" : "!! 不符");
    }

    /* ---- 3) POST /save 用非法地址：应 400，且不能落盘 ---- */
    {
        char out[192] = {0};
        int st = selftest_post("/save",
                               "ssid=selftest&pass=&uri=http%3A%2F%2Fexample.com",
                               out, sizeof(out));
        ESP_LOGI(TAG, "[自检] POST /save(非法 uri) -> HTTP %d 期望 400  %s | %.80s",
                 st, (st == 400) ? "OK" : "!! 不符", out);
    }

    /* ---- 4) POST /save 用合法地址：应 200，随后设备会重启 ---- */
    {
        o431_config_t cfg;
        config_load(&cfg);

        char enc_ssid[CFG_SSID_MAX * 3];
        char enc_pass[CFG_PASS_MAX * 3];
        char enc_uri[CFG_URI_MAX * 3];
        selftest_urlenc(cfg.wifi_ssid, enc_ssid, sizeof(enc_ssid));
        selftest_urlenc(cfg.wifi_pass, enc_pass, sizeof(enc_pass));
        selftest_urlenc(cfg.ws_uri, enc_uri, sizeof(enc_uri));

        char body[1200];
        snprintf(body, sizeof(body), "ssid=%s&pass=%s&uri=%s",
                 enc_ssid, enc_pass, enc_uri);

        char out[192] = {0};
        int st = selftest_post("/save", body, out, sizeof(out));
        ESP_LOGI(TAG, "[自检] POST /save(合法 uri) -> HTTP %d 期望 200  %s | %.80s",
                 st, (st == 200) ? "OK" : "!! 不符", out);
        ESP_LOGW(TAG, "[自检] 注意：这一步会把当前配置回写进 NVS，随后设备重启");
    }
}
#endif

void prov_run(void)
{
    /* captive portal 会引来一堆杂七杂八的请求，把这几类日志降级免得刷屏 */
    esp_log_level_set("httpd_uri", ESP_LOG_ERROR);
    esp_log_level_set("httpd_txrx", ESP_LOG_ERROR);
    esp_log_level_set("httpd_parse", ESP_LOG_ERROR);

    /* AP netif 通常已由 main.c 的 wifi_stack_init() 建好；这里只做兜底
     * （注意 esp_netif_create_default_wifi_ap() 返回的是 netif 指针，不是 esp_err_t） */
    if (esp_netif_get_handle_from_ifkey("WIFI_AP_DEF") == NULL) {
        if (esp_netif_create_default_wifi_ap() == NULL) {
            ESP_LOGE(TAG, "创建 SoftAP netif 失败，重启重试");
            vTaskDelay(pdMS_TO_TICKS(2000));
            esp_restart();
        }
    }
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                               &prov_wifi_event, NULL));

    prov_wifi_start_ap();

    /* 先扫描：此时还没手机连上，占射频不会影响任何人 */
    scan_aps();

    set_captiveportal_uri();

    if (start_webserver() == NULL) {
        ESP_LOGE(TAG, "HTTP 服务启动失败，重启重试");
        vTaskDelay(pdMS_TO_TICKS(2000));
        esp_restart();
    }

    dns_server_config_t dns = DNS_SERVER_CONFIG_SINGLE("*", "WIFI_AP_DEF");
    if (start_dns_server(&dns) == NULL) {
        ESP_LOGW(TAG, "DNS 服务启动失败，captive portal 可能不自动弹出");
    }

#if PROV_SELFTEST
    prov_selftest();
#endif

    ESP_LOGW(TAG, "==== 配网模式 ====");
    ESP_LOGW(TAG, "  1. 手机连接热点: %s", s_ap_ssid);
    ESP_LOGW(TAG, "  2. 浏览器打开:   http://192.168.4.1");
    ESP_LOGW(TAG, "  （没人连着热点超过 %d 分钟会自动重启重试）", PROV_IDLE_MS / 60000);

    /*
     * 只要还有手机连着热点就不重启 —— 用户多半正在填表。
     * 一台都没连、持续空闲到 PROV_IDLE_MS 才重启：
     *   - 没配过网：重启后仍然进配网（顺便刷新一次 AP/HTTP 服务）
     *   - 配过网但连不上路由器：重启后会再去连一次真实 WiFi
     */
    int64_t idle_since = esp_timer_get_time();
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(1000));

        if (s_ap_clients > 0) {
            idle_since = esp_timer_get_time();
            continue;
        }
        if (esp_timer_get_time() - idle_since > (int64_t)PROV_IDLE_MS * 1000) {
            ESP_LOGW(TAG, "空闲 %d 分钟无人连接，重启重试", PROV_IDLE_MS / 60000);
            esp_restart();
        }
    }
}
