// O431 ESP32-CAM 上传器：相机 JPEG 走 WebSocket，遥测/指令走 MQTT

#include <stdio.h>
#include <stdbool.h>
#include <string.h>
#include <time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "nvs_flash.h"

#include "esp_camera.h"
#include "esp_http_client.h"
#include "esp_sntp.h"

#include <strings.h>
#include <sys/time.h>

#include "config_store.h"
#include "mqtt_uplink.h"
#include "prov.h"
#include "uart_bridge.h"
#include "ws_client.h"

// 后端地址存 NVS，由网页配网修改；默认值见 config_store.h
#define WIFI_CONNECT_ATTEMPTS   3
#define WIFI_CONNECT_TIMEOUT_MS 15000

// 连续快速上电 N 次强制进配网（间隔须小于 CLEAR_MS）
#define BOOT_COUNT_TO_PROV   3
#define BOOT_COUNT_CLEAR_MS  10000

// 自适应码率：目标带宽固定，帧大自动降帧率
#define TARGET_BPS      2000000
#define FPS_MAX         30
#define FPS_MIN         5

// 重连退避上限（1/2/4/8/16s 循环）
#define RETRY_MAX_MS    15000

// 任务栈（字节）；send_task 需跑 wss 的 mbedTLS 握手，栈要留足
#define CAPTURE_TASK_STACK  6144
#define SEND_TASK_STACK     20480

// AI-Thinker ESP32-CAM 固定接线
#define CAM_PIN_PWDN   32
#define CAM_PIN_RESET  -1
#define CAM_PIN_XCLK    0
#define CAM_PIN_SIOD   26
#define CAM_PIN_SIOC   27
#define CAM_PIN_D7     35
#define CAM_PIN_D6     34
#define CAM_PIN_D5     39
#define CAM_PIN_D4     36
#define CAM_PIN_D3     21
#define CAM_PIN_D2     19
#define CAM_PIN_D1     18
#define CAM_PIN_D0      5
#define CAM_PIN_VSYNC  25
#define CAM_PIN_HREF   23
#define CAM_PIN_PCLK   22

static const char *TAG = "o431_cam";

static EventGroupHandle_t s_wifi_event_group;
#define WIFI_CONNECTED_BIT BIT0

// 运行期配置：启动时从 NVS 加载，配网页可改
static o431_config_t s_cfg;

// 进入正常模式后才自动重连，避免与启动重试逻辑冲突
static volatile bool s_auto_reconnect = false;

// WiFi / IP 事件处理
static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                               int32_t event_id, void *event_data)
{
    (void)arg;
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        if (s_auto_reconnect) {
            ESP_LOGW(TAG, "Wi-Fi 断开，重连中...");
            esp_wifi_connect();
        }
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
        ESP_LOGI(TAG, "Wi-Fi 已连接, IP: " IPSTR, IP2STR(&event->ip_info.ip));
        xEventGroupSetBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
    }
}

// WiFi 协议栈初始化（STA 与 AP netif 提前建好）
static void wifi_stack_init(void)
{
    s_wifi_event_group = xEventGroupCreate();

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    esp_netif_create_default_wifi_ap();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, NULL));

    esp_wifi_set_ps(WIFI_PS_NONE);
}

// 尝试连接 WiFi（允许开放热点），timeout_ms 内连上返回 true
static bool wifi_try_connect(const char *ssid, const char *pass, int timeout_ms)
{
    wifi_config_t wc;
    memset(&wc, 0, sizeof(wc));
    snprintf((char *)wc.sta.ssid, sizeof(wc.sta.ssid), "%s", ssid);
    snprintf((char *)wc.sta.password, sizeof(wc.sta.password), "%s", pass);
    wc.sta.threshold.authmode = WIFI_AUTH_OPEN;

    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_wifi_set_config(WIFI_IF_STA, &wc));
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_wifi_start());

    xEventGroupClearBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
    esp_wifi_connect();

    EventBits_t bits = xEventGroupWaitBits(s_wifi_event_group, WIFI_CONNECTED_BIT,
                                           pdFALSE, pdTRUE,
                                           pdMS_TO_TICKS(timeout_ms));
    return (bits & WIFI_CONNECTED_BIT) != 0;
}

// HTTP 时间兜底：取百度 Date 头（部分网络封 UDP 123）
typedef struct {
    char date[64];
    bool got;
} http_date_ctx_t;

// 抓取响应里的 Date 头
static esp_err_t http_date_event(esp_http_client_event_t *evt)
{
    http_date_ctx_t *ctx = (http_date_ctx_t *)evt->user_data;

    if (evt->event_id == HTTP_EVENT_ON_HEADER && ctx != NULL && evt->header_key != NULL &&
        evt->header_value != NULL && strcasecmp(evt->header_key, "Date") == 0) {
        snprintf(ctx->date, sizeof(ctx->date), "%s", evt->header_value);
        ctx->got = true;
    }
    return ESP_OK;
}

// 解析 HTTP Date 字符串为 epoch
static bool parse_http_date(const char *s, time_t *out)
{
    static const char kMonths[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    char mon[4] = {0};
    int day = 0;
    int year = 0;
    int hh = 0;
    int mm = 0;
    int ss = 0;

    if (sscanf(s, "%*3s, %d %3s %d %d:%d:%d", &day, mon, &year, &hh, &mm, &ss) != 6) {
        return false;
    }

    const char *p = strstr(kMonths, mon);
    if (p == NULL) {
        return false;
    }
    const int month = (int)((p - kMonths) / 3) + 1;

    if (day < 1 || day > 31 || year < 2024 || year > 2035 || hh > 23 || mm > 59 ||
        ss > 59) {
        return false;
    }

    const int a = (14 - month) / 12;
    const int y = year + 4800 - a;
    const int m = month + 12 * a - 3;
    const long jdn = day + (153 * m + 2) / 5 + 365L * y + y / 4 - y / 100 + y / 400 -
                     32045;
    const long days = jdn - 2440588L;

    if (days < 0) {
        return false;
    }
    *out = (time_t)((long long)days * 86400LL + hh * 3600LL + mm * 60LL + ss);
    return true;
}

// 通过 HTTP Date 头对时
static bool http_time_sync(void)
{
    http_date_ctx_t ctx = {0};
    esp_http_client_config_t cfg = {
        .url = "http://www.baidu.com/",
        .timeout_ms = 5000,
        .method = HTTP_METHOD_GET,
        .event_handler = http_date_event,
        .user_data = &ctx,
    };

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (client == NULL) {
        ESP_LOGW(TAG, "HTTP 校时: 创建 client 失败");
        return false;
    }

    const esp_err_t err = esp_http_client_perform(client);
    esp_http_client_cleanup(client);

    if (!ctx.got) {
        ESP_LOGW(TAG, "HTTP 校时失败: 没有拿到 Date 头 (%s)", esp_err_to_name(err));
        return false;
    }

    time_t epoch = 0;
    if (!parse_http_date(ctx.date, &epoch)) {
        ESP_LOGW(TAG, "HTTP 校时失败: Date 头无法解析: %s", ctx.date);
        return false;
    }

    struct timeval tv = {
        .tv_sec = epoch,
        .tv_usec = 0,
    };
    if (settimeofday(&tv, NULL) != 0) {
        ESP_LOGW(TAG, "HTTP 校时失败: settimeofday 返回错误");
        return false;
    }

    ESP_LOGI(TAG, "HTTP 校时成功: %s -> %lld", ctx.date, (long long)epoch);
    return true;
}

// ws:// 模式下 NTP 后台跑；20s 没时间则试百度兜底
static void http_time_fallback_task(void *arg)
{
    (void)arg;

    for (int i = 0; i < 40; ++i) {
        if (time(NULL) >= (time_t)1577836800) {
            vTaskDelete(NULL);
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }

    (void)http_time_sync();
    vTaskDelete(NULL);
}

// 启动 NTP 对时（wss 需等待，ws 不阻塞）
static void sync_time(bool required)
{
    esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, "pool.ntp.org");
    esp_sntp_init();

    if (!required) {
        ESP_LOGI(TAG, "已启动 NTP 对时（ws:// 不依赖时间，不等待）");
        xTaskCreate(http_time_fallback_task, "http_time", 6144, NULL, 2, NULL);
        return;
    }

    ESP_LOGI(TAG, "等待 NTP 对时（wss 证书校验需要正确时间）...");
    for (int i = 0; i < 30; ++i) {
        time_t now = 0;
        struct tm ti;
        time(&now);
        localtime_r(&now, &ti);
        if (ti.tm_year >= (2020 - 1900)) {
            ESP_LOGI(TAG, "时间已同步: %04d-%02d-%02d %02d:%02d:%02d",
                     ti.tm_year + 1900, ti.tm_mon + 1, ti.tm_mday,
                     ti.tm_hour, ti.tm_min, ti.tm_sec);
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }

    ESP_LOGW(TAG, "NTP 对时超时，尝试百度 Date 头兜底...");
    if (http_time_sync()) {
        time_t now = 0;
        struct tm ti;
        time(&now);
        localtime_r(&now, &ti);
        ESP_LOGI(TAG, "HTTP 兜底后时间: %04d-%02d-%02d %02d:%02d:%02d",
                 ti.tm_year + 1900, ti.tm_mon + 1, ti.tm_mday, ti.tm_hour, ti.tm_min,
                 ti.tm_sec);
    } else {
        ESP_LOGW(TAG, "NTP 和 HTTP 都失败：wss 握手可能因证书校验失败；热点一般能通 UDP 123");
    }
}

// 初始化 OV2640 相机（QVGA JPEG）
static esp_err_t camera_init(void)
{
    camera_config_t config;
    memset(&config, 0, sizeof(config));

    config.ledc_channel = LEDC_CHANNEL_0;
    config.ledc_timer   = LEDC_TIMER_0;

    config.pin_pwdn     = CAM_PIN_PWDN;
    config.pin_reset    = CAM_PIN_RESET;
    config.pin_xclk     = CAM_PIN_XCLK;
    config.pin_sccb_sda = CAM_PIN_SIOD;
    config.pin_sccb_scl = CAM_PIN_SIOC;

    config.pin_d0       = CAM_PIN_D0;
    config.pin_d1       = CAM_PIN_D1;
    config.pin_d2       = CAM_PIN_D2;
    config.pin_d3       = CAM_PIN_D3;
    config.pin_d4       = CAM_PIN_D4;
    config.pin_d5       = CAM_PIN_D5;
    config.pin_d6       = CAM_PIN_D6;
    config.pin_d7       = CAM_PIN_D7;

    config.pin_vsync    = CAM_PIN_VSYNC;
    config.pin_href     = CAM_PIN_HREF;
    config.pin_pclk     = CAM_PIN_PCLK;

    config.xclk_freq_hz = 20000000;
    config.pixel_format = PIXFORMAT_JPEG;
    config.frame_size   = FRAMESIZE_QVGA;
    config.jpeg_quality = 12;

#ifdef CONFIG_SPIRAM
    config.fb_location  = CAMERA_FB_IN_PSRAM;
    config.fb_count     = 2;
    config.grab_mode    = CAMERA_GRAB_LATEST;
#else
    config.fb_location  = CAMERA_FB_IN_DRAM;
    config.fb_count     = 1;
    config.grab_mode    = CAMERA_GRAB_WHEN_EMPTY;
#endif

    esp_err_t err = esp_camera_init(&config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "摄像头初始化失败: 0x%x", err);
        return err;
    }
    ESP_LOGI(TAG, "摄像头就绪: QVGA(320x240) JPEG");
    return ESP_OK;
}

static ws_client_t *s_ws = NULL;
static volatile int s_ws_retry = 0;      // 连续连接失败次数

// 连接状态镜像（避免直接读 s_ws 造成 use-after-free）
static volatile bool s_ws_up = false;

// 帧邮筒：深度 1，只保留最新一帧
static QueueHandle_t s_fb_queue = NULL;

// 由发送任务按帧大小更新的抓帧间隔
static volatile int32_t s_capture_interval_us = 1000000 / FPS_MAX;

// 两任务的栈余量（字节）
static volatile uint32_t s_cap_hw = 0;
static volatile uint32_t s_send_hw = 0;

// 每 2 秒打印一次的统计（临界区保护）
typedef struct {
    uint32_t captures;      // 抓到的帧数
    uint32_t frames;        // 成功发出的帧数
    uint32_t errors;        // 发送失败次数
    uint32_t dropped;       // 因队列满被丢弃的旧帧
    uint64_t bytes;         // 发出的总字节数
    uint64_t cap_us;        // 累计抓帧耗时
    uint64_t send_us;       // 累计发送耗时
    size_t last_len;        // 最近一帧大小
} cam_stats_t;

static cam_stats_t s_stats;
static portMUX_TYPE s_stats_mux = portMUX_INITIALIZER_UNLOCKED;

// 目标码率固定，用帧大小反推抓帧间隔
static int32_t adaptive_interval_us(size_t frame_len)
{
    int64_t us = (int64_t)frame_len * 8 * 1000000 / TARGET_BPS;
    const int32_t min_us = 1000000 / FPS_MAX;
    const int32_t max_us = 1000000 / FPS_MIN;
    if (us < min_us) us = min_us;
    if (us > max_us) us = max_us;
    return (int32_t)us;
}

// 确保 WebSocket 连接（带设备 ID，失败计数重试）
static void ws_ensure_connected(void)
{
    if (ws_is_connected(s_ws)) {
        s_ws_up = true;
        return;
    }
    if (s_ws != NULL) {
        ws_close(s_ws);
        s_ws = NULL;
    }
    char uri[sizeof(s_cfg.ws_uri) + 32];
    if (strstr(s_cfg.ws_uri, "device=") != NULL) {
        snprintf(uri, sizeof(uri), "%s", s_cfg.ws_uri);
    } else {
        char dev[8];
        o431_device_id(dev);
        snprintf(uri, sizeof(uri), "%s%cdevice=%s", s_cfg.ws_uri,
                 strchr(s_cfg.ws_uri, '?') != NULL ? '&' : '?', dev);
    }
    s_ws = ws_connect(uri, 8000);
    if (s_ws != NULL) {
        s_ws_retry = 0;
        s_ws_up = true;
        ESP_LOGI(TAG, "WebSocket 已连接");
    } else {
        s_ws_retry++;
        s_ws_up = false;
        ESP_LOGW(TAG, "WebSocket 连接失败（第 %d 次）", s_ws_retry);
    }
}

// 发送一帧 JPEG；失败关闭连接
static esp_err_t ws_send_frame(const uint8_t *data, size_t len)
{
    if (!ws_is_connected(s_ws)) {
        s_ws_up = false;
        return ESP_FAIL;
    }
    if (ws_send_bin(s_ws, data, len) != 0) {
        ws_close(s_ws);
        s_ws = NULL;
        s_ws_up = false;
        return ESP_FAIL;
    }
    return ESP_OK;
}

// 抓帧任务：按自适应间隔抓帧并投递（丢旧留新）
static void capture_task(void *arg)
{
    (void)arg;
    int64_t next_us = esp_timer_get_time();

    while (true) {
        next_us += s_capture_interval_us;
        int64_t wait_us = next_us - esp_timer_get_time();
        if (wait_us > 0) {
            vTaskDelay(pdMS_TO_TICKS((wait_us + 999) / 1000));
        } else {
            next_us = esp_timer_get_time();
        }

        int64_t t0 = esp_timer_get_time();
        camera_fb_t *fb = esp_camera_fb_get();
        int64_t t1 = esp_timer_get_time();
        if (fb == NULL) {
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }

        camera_fb_t *old = NULL;
        bool dropped = false;
        if (xQueueReceive(s_fb_queue, &old, 0) == pdTRUE) {
            esp_camera_fb_return(old);
            dropped = true;
        }
        if (xQueueSend(s_fb_queue, &fb, 0) != pdTRUE) {
            esp_camera_fb_return(fb);
            dropped = true;
        }

        s_cap_hw = (uint32_t)uxTaskGetStackHighWaterMark(NULL);
        portENTER_CRITICAL(&s_stats_mux);
        s_stats.captures++;
        s_stats.cap_us += (uint64_t)(t1 - t0);
        if (dropped) {
            s_stats.dropped++;
        }
        portEXIT_CRITICAL(&s_stats_mux);
    }
}

// 发送任务：消费帧、维持连接、自适应码率
static void send_task(void *arg)
{
    (void)arg;

    while (true) {
        camera_fb_t *fb = NULL;
        if (xQueueReceive(s_fb_queue, &fb, pdMS_TO_TICKS(200)) != pdTRUE) {
            if (!ws_is_connected(s_ws)) {
                ws_ensure_connected();
            }
            continue;
        }

        if (!ws_is_connected(s_ws)) {
            esp_camera_fb_return(fb);
            ws_ensure_connected();
            if (!ws_is_connected(s_ws)) {
                int shift = (s_ws_retry > 5) ? 5 : s_ws_retry;
                int delay_ms = 1000 << shift;
                if (delay_ms > RETRY_MAX_MS) delay_ms = RETRY_MAX_MS;
                vTaskDelay(pdMS_TO_TICKS(delay_ms));
            }
            continue;
        }

        int64_t t0 = esp_timer_get_time();
        esp_err_t err = ws_send_frame(fb->buf, fb->len);
        int64_t t1 = esp_timer_get_time();

        const size_t frame_len = fb->len;
        esp_camera_fb_return(fb);

        s_capture_interval_us = adaptive_interval_us(frame_len);

        s_send_hw = (uint32_t)uxTaskGetStackHighWaterMark(NULL);
        portENTER_CRITICAL(&s_stats_mux);
        s_stats.frames++;
        s_stats.bytes += frame_len;
        s_stats.send_us += (uint64_t)(t1 - t0);
        s_stats.last_len = frame_len;
        if (err != ESP_OK) {
            s_stats.errors++;
        }
        portEXIT_CRITICAL(&s_stats_mux);

        if (err != ESP_OK) {
            vTaskDelay(pdMS_TO_TICKS(500));
        }
    }
}

// 正常运行满 CLEAR_MS 后清零上电计数
static void boot_count_clear_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(BOOT_COUNT_CLEAR_MS));
    config_boot_count_clear();
    vTaskDelete(NULL);
}

// 应用入口：初始化 + 启动任务 + 统计
void app_main(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    wifi_stack_init();

    const int boot_n = config_boot_count_inc();
    ESP_LOGI(TAG, "本次上电计数: %d (连续 %d 次进配网)", boot_n, BOOT_COUNT_TO_PROV);
    if (boot_n >= BOOT_COUNT_TO_PROV) {
        ESP_LOGW(TAG, "连续快速上电 %d 次 -> 强制进入配网模式", boot_n);
        config_boot_count_clear();
        prov_run();
    }

    xTaskCreate(boot_count_clear_task, "boot_cnt_clr", 3072, NULL, 3, NULL);

    config_load(&s_cfg);

    if (!config_has_wifi()) {
        ESP_LOGW(TAG, "尚未配网（WiFi 为空），进入配网模式");
        prov_run();
    }

    bool connected = false;
    for (int i = 0; i < WIFI_CONNECT_ATTEMPTS && !connected; ++i) {
        ESP_LOGI(TAG, "连接 Wi-Fi \"%s\" (%d/%d)...",
                 s_cfg.wifi_ssid, i + 1, WIFI_CONNECT_ATTEMPTS);
        connected = wifi_try_connect(s_cfg.wifi_ssid, s_cfg.wifi_pass,
                                     WIFI_CONNECT_TIMEOUT_MS);
        if (!connected) {
            ESP_LOGW(TAG, "连接失败，稍后重试");
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }

    if (!connected) {
        ESP_LOGE(TAG, "连不上 Wi-Fi \"%s\"，进入配网模式", s_cfg.wifi_ssid);
        prov_run();
    }

    s_auto_reconnect = true;

    sync_time(strncmp(s_cfg.ws_uri, "wss://", 6) == 0);

    if (camera_init() != ESP_OK) {
        return;
    }

    s_fb_queue = xQueueCreate(1, sizeof(camera_fb_t *));
    if (s_fb_queue == NULL) {
        ESP_LOGE(TAG, "创建帧队列失败");
        return;
    }

    ESP_LOGI(TAG, "开始上传到 %s", s_cfg.ws_uri);
    ESP_LOGI(TAG, "自适应码率: 目标 %d bps | 帧率 %d~%d fps (帧大自动降帧率)",
             TARGET_BPS, FPS_MIN, FPS_MAX);

    // 先起 UART 桥，再起 MQTT（顺序不能反）
    o431_bridge_start();
    o431_mqtt_uplink_start(&s_cfg);

    // 抓帧/发送放 APP CPU(1)，PRO CPU(0) 留给 Wi-Fi/LWIP
    xTaskCreatePinnedToCore(capture_task, "cam_capture", CAPTURE_TASK_STACK, NULL, 5, NULL, 1);
    xTaskCreatePinnedToCore(send_task, "cam_send", SEND_TASK_STACK, NULL, 6, NULL, 1);

    int64_t win_start_us = esp_timer_get_time();
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(2000));

        int64_t now_us = esp_timer_get_time();
        double secs = (now_us - win_start_us) / 1000000.0;

        cam_stats_t st;
        portENTER_CRITICAL(&s_stats_mux);
        st = s_stats;
        memset(&s_stats, 0, sizeof(s_stats));
        portEXIT_CRITICAL(&s_stats_mux);

        const uint32_t frames = st.frames;
        ESP_LOGI(TAG,
                 "WS %s(重试%d) | 发送 %.1f fps | 抓帧 %.1f fps | %.1f KB/s | "
                 "均帧 %u B | 抓帧 %.1fms | 发送 %.1fms | 丢 %u | 失败 %u | "
                 "栈余量 抓%u/发%u B",
                 s_ws_up ? "在线" : "断开",
                 s_ws_retry,
                 frames / secs,
                 st.captures / secs,
                 (st.bytes / secs) / 1024.0,
                 (unsigned)(frames ? st.bytes / frames : 0),
                 st.cap_us / 1000.0 / (st.captures ? st.captures : 1),
                 st.send_us / 1000.0 / (frames ? frames : 1),
                 (unsigned)st.dropped,
                 (unsigned)st.errors,
                 (unsigned)s_cap_hw,
                 (unsigned)s_send_hw);

        win_start_us = now_us;
    }
}
