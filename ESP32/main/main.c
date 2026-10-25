/*
 * O431 ESP32-CAM -> 后端 上传器（WebSocket 版）
 *
 * 为什么用 WebSocket：
 *   每帧一次 HTTP 请求-响应，会被网络 RTT 拖死（走 HTTPS/Cloudflare 时只剩 ~1fps）。
 *   WebSocket 一条长连接，发帧不等回包，帧率只受相机和带宽限制。
 *
 * 上传：ws(s)://.../api/camera/upload?token=xxx   (二进制 JPEG)
 * 后端会把帧缓存/录制，并通过 /api/camera/live 推给浏览器。
 *
 * 上行策略（2026-10 优化）：
 *   1) 抓帧（capture_task）和发送（send_task）分成两个任务，用深度 1 的队列解耦；
 *      网络慢时丢的是队列里的旧帧，而不是让延迟越堆越高。
 *   2) 自适应码率：目标带宽固定，帧大就自动降帧率、帧小就跑满 FPS_MAX，
 *      避免带宽打满后 TCP 排队导致的整体卡顿。
 */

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
#include "esp_sntp.h"

#include "config_store.h"
#include "mqtt_uplink.h"
#include "prov.h"
#include "uart_bridge.h"
#include "ws_client.h"

/* ======================= 需要你改的配置 ======================= */

/* 后端 WebSocket 地址（token 必须和后端 O431_CAM_TOKEN 一致）
 *
 * 不再写死在这里 —— 存在 NVS 里，用"网页配网"改：
 *   设备连不上已保存的 WiFi 时自动开热点 O431-CAM-xxxx，
 *   手机连上后打开 http://192.168.4.1 填 WiFi 和后端地址，保存即生效。
 * 出厂默认值见 config_store.h（O431_DEFAULT_WS_URI 等）。
 *
 * 用 wss 的三个前提：
 *   1) 设备时间必须正确 —— 证书校验依赖它，所以 app_main 会等 NTP 对时。
 *      启动日志出现 "NTP 对时超时" 的话，握手会以证书错误收场。
 *   2) TCP+TLS 握手发生在 send_task 里，它的栈要够大（见 SEND_TASK_STACK）。
 *   3) 后端必须真的在 test.o431.dpdns.org 后面（cloudflared 隧道指到 5555）。
 */

/* 连不上 WiFi 时重试几次，仍然失败就进配网模式 */
#define WIFI_CONNECT_ATTEMPTS   3
#define WIFI_CONNECT_TIMEOUT_MS 15000

/*
 * 连续"快速"上电几次就强制进配网（每次上电到下一次间隔必须小于 CLEAR_MS）。
 * 用于已经配好之后想再改配置 —— WiFi 连得上时没有别的触发条件。
 */
#define BOOT_COUNT_TO_PROV   3
#define BOOT_COUNT_CLEAR_MS  10000

/*
 * 自适应码率（bit/s）：按你的实际上行能力调。
 *   手机热点 / 4G 上行一般 1.5~3 Mbps 比较稳；填太大反而会因排队而卡顿。
 * 帧小的时候跑满 FPS_MAX；帧大时按 TARGET_BPS 自动降帧率（最低 FPS_MIN）。
 */
#define TARGET_BPS      2000000
#define FPS_MAX         30
#define FPS_MIN         5

/* 重连退避上限（ms）：1000<<n，n 封顶 4 -> 1/2/4/8/16s 循环 */
#define RETRY_MAX_MS    15000

/*
 * 任务栈（字节）。ESP-IDF 的 usStackDepth 单位是字节，不是字。
 * send_task 里要跑 wss 的 mbedTLS 握手，栈给小了会直接栈溢出 panic，
 * 所以给它留足（纯 ws:// 时 8KB 也够，但没必要为省这点 RAM 冒险）。
 */
#define CAPTURE_TASK_STACK  6144
#define SEND_TASK_STACK     20480

/* ============================================================= */

/* AI-Thinker ESP32-CAM 固定接线 */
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

/* 运行期配置：启动时从 NVS 加载（见 config_store.c），配网页可改 */
static o431_config_t s_cfg;

/* ------------------------------------------------------------------ */
/* Wi-Fi                                                              */
/* ------------------------------------------------------------------ */

/*
 * 只在"已连上、进入正常模式"之后才自动重连。
 * 启动阶段的连接尝试和配网模式都由代码显式控制，
 * 否则 STA_DISCONNECTED 里的 esp_wifi_connect() 会和重试逻辑互相打架。
 */
static volatile bool s_auto_reconnect = false;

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

/*
 * WiFi 协议栈初始化，整个生命周期只做一次。
 *
 * STA 和 AP 两个 netif 都提前建好：AP 那个是配网模式要用的，平时只是挂着
 * 不工作。提前建好可以让 prov_run() 不用关心 netif 的创建顺序。
 */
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

    esp_wifi_set_ps(WIFI_PS_NONE);   /* 关省电，降低延迟抖动 */
}

/*
 * 尝试连接指定 WiFi，在 timeout_ms 内连上返回 true。
 *
 * authmode 用 WIFI_AUTH_OPEN 而不是原来的 WIFI_AUTH_WPA2_PSK：
 * 开放热点（无密码）也要能连上，否则配网页填了开放网络必然失败。
 *
 * 后面几个调用用 WITHOUT_ABORT：重试时 WiFi 已经 start 过了，
 * set_mode/start 会返回 ESP_ERR_WIFI_STATE，那不是错误。
 */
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

static void sync_time(bool required)
{
    esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, "pool.ntp.org");  /* 只配 1 个，避免超出 MAX_SERVERS */
    esp_sntp_init();

    if (!required) {
        /* ws:// 不校验证书，对时后台慢慢做就行，不阻塞启动 */
        ESP_LOGI(TAG, "已启动 NTP 对时（ws:// 不依赖时间，不等待）");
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
    ESP_LOGW(TAG, "NTP 对时超时：wss 握手会因证书校验失败；热点一般能通 UDP 123");
}

/* ------------------------------------------------------------------ */
/* Camera                                                             */
/* ------------------------------------------------------------------ */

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

/* ------------------------------------------------------------------ */
/* WebSocket 上传                                                      */
/* ------------------------------------------------------------------ */

static ws_client_t *s_ws = NULL;
static volatile int s_ws_retry = 0;      /* 连续连接失败次数，连上即清零 */

/*
 * 只给日志用的连接状态镜像。
 * app_main 不能直接读 s_ws：ws_ensure_connected() 里 ws_close(s_ws) 和 s_ws=NULL
 * 之间有个窗口，另一个任务去读就会 use-after-free。
 */
static volatile bool s_ws_up = false;

/* 帧邮筒：深度 1，里面永远只有“最新的一帧” */
static QueueHandle_t s_fb_queue = NULL;

/* 由发送任务根据上一帧大小更新；抓帧任务读取它来控制抓帧节奏 */
static volatile int32_t s_capture_interval_us = 1000000 / FPS_MAX;

/* 两个任务的栈余量（字节）。注意 ESP-IDF 的 uxTaskGetStackHighWaterMark()
 * 返回的就是字节（不同于原版 FreeRTOS 的“字”），所以日志里不要再乘 sizeof。 */
static volatile uint32_t s_cap_hw = 0;
static volatile uint32_t s_send_hw = 0;

/* ---- 每 2 秒打印一次的统计（两个任务都写，临界区保护） ---- */
typedef struct {
    uint32_t captures;      /* 抓到的帧数 */
    uint32_t frames;        /* 成功发出的帧数 */
    uint32_t errors;        /* 发送失败次数 */
    uint32_t dropped;       /* 因队列满被丢弃的旧帧 */
    uint64_t bytes;         /* 发出的总字节数 */
    uint64_t cap_us;        /* 累计抓帧耗时 */
    uint64_t send_us;       /* 累计发送耗时 */
    size_t last_len;        /* 最近一帧大小 */
} cam_stats_t;

static cam_stats_t s_stats;
static portMUX_TYPE s_stats_mux = portMUX_INITIALIZER_UNLOCKED;

/** 目标码率固定，用帧大小反推下一次抓帧间隔 */
static int32_t adaptive_interval_us(size_t frame_len)
{
    int64_t us = (int64_t)frame_len * 8 * 1000000 / TARGET_BPS;
    const int32_t min_us = 1000000 / FPS_MAX;
    const int32_t max_us = 1000000 / FPS_MIN;
    if (us < min_us) us = min_us;
    if (us > max_us) us = max_us;
    return (int32_t)us;
}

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
    s_ws = ws_connect(s_cfg.ws_uri, 8000);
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

/* ------------------------------------------------------------------ */
/* 任务 1：抓帧（生产者）                                              */
/* ------------------------------------------------------------------ */

/*
 * 只负责抓帧并投进邮筒。邮筒已满就先把旧帧还掉再放新帧，
 * 也就是“丢旧留新”，无线网络慢的时候不会积压延迟。
 */
static void capture_task(void *arg)
{
    (void)arg;
    int64_t next_us = esp_timer_get_time();

    while (true) {
        /* 按发送任务算出的间隔限速（同时避免空转重复抓同一帧） */
        next_us += s_capture_interval_us;
        int64_t wait_us = next_us - esp_timer_get_time();
        if (wait_us > 0) {
            vTaskDelay(pdMS_TO_TICKS((wait_us + 999) / 1000));
        } else {
            next_us = esp_timer_get_time();   /* 落后了就重新对齐，不追帧 */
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
            esp_camera_fb_return(old);   /* 队列里的旧帧直接丢弃 */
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

/* ------------------------------------------------------------------ */
/* 任务 2：发送（消费者）                                              */
/* ------------------------------------------------------------------ */

static void send_task(void *arg)
{
    (void)arg;

    while (true) {
        camera_fb_t *fb = NULL;
        if (xQueueReceive(s_fb_queue, &fb, pdMS_TO_TICKS(200)) != pdTRUE) {
            /* 暂时没有帧也要维持连接（含断线重连） */
            if (!ws_is_connected(s_ws)) {
                ws_ensure_connected();
            }
            continue;
        }

        if (!ws_is_connected(s_ws)) {
            /*
             * 先把帧还给驱动，再去握手。
             * wss 的握手（TCP + TLS）最长要 8s，攥着一帧不放会让相机少一个缓冲：
             * send_task 占 1 个 + capture_task 占 1 个 = fb_count(2) 全满，
             * DMA 没有可写的目标，capture_task 就会打出
             * "cam_hal: Failed to get frame: timeout"（内部超时 4s）。
             */
            esp_camera_fb_return(fb);
            ws_ensure_connected();
            if (!ws_is_connected(s_ws)) {
                int shift = (s_ws_retry > 5) ? 5 : s_ws_retry;
                int delay_ms = 1000 << shift;      /* 1,2,4,8,16s 循环 */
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

        /* 自适应码率：用刚发出的这一帧大小决定下一次抓帧间隔 */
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
            vTaskDelay(pdMS_TO_TICKS(500));   /* ws_send_frame 已关闭连接 */
        }
    }
}

/* ------------------------------------------------------------------ */
/* 主入口：初始化 + 统计                                              */
/* ------------------------------------------------------------------ */

/*
 * 设备正常跑满 BOOT_COUNT_CLEAR_MS 就把上电计数清零。
 * 有了这一步，"连续上电 3 次"才必须是快速连续的（每次间隔不到 10 秒），
 * 平时正常用几天也不会误触发。
 */
static void boot_count_clear_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(BOOT_COUNT_CLEAR_MS));
    config_boot_count_clear();
    vTaskDelete(NULL);
}

void app_main(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    wifi_stack_init();

    /*
     * 快速连续上电 -> 强制进配网。
     * 这是"已经配好之后想再改配置"的入口：WiFi 连得上时没有别的办法进配网页。
     */
    const int boot_n = config_boot_count_inc();
    ESP_LOGI(TAG, "本次上电计数: %d (连续 %d 次进配网)", boot_n, BOOT_COUNT_TO_PROV);
    if (boot_n >= BOOT_COUNT_TO_PROV) {
        ESP_LOGW(TAG, "连续快速上电 %d 次 -> 强制进入配网模式", boot_n);
        config_boot_count_clear();
        prov_run();   /* 不返回 */
    }

    xTaskCreate(boot_count_clear_task, "boot_cnt_clr", 3072, NULL, 3, NULL);

    config_load(&s_cfg);

    /*
     * 固件里不硬编码任何 WiFi：没配过网就一律进配网模式，
     * 不去尝试连接（也没有默认账号密码可试）。
     */
    if (!config_has_wifi()) {
        ESP_LOGW(TAG, "尚未配网（WiFi 为空），进入配网模式");
        prov_run();   /* 不返回 */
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

    /* 连不上已保存的 WiFi（换地方了 / 密码变了）：开热点让用户改 */
    if (!connected) {
        ESP_LOGE(TAG, "连不上 Wi-Fi \"%s\"，进入配网模式", s_cfg.wifi_ssid);
        prov_run();   /* 不返回 */
    }

    s_auto_reconnect = true;   /* 之后的断线交给事件回调自动重连 */

    /* wss 要校验证书，必须先有正确时间；ws:// 就不必等 */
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

    /*
     * 通道分工（2026-10 定稿）：
     *   - 相机 JPEG：WebSocket（s_cfg.ws_uri，见 ws_client.c）
     *   - 遥测（热成像 / 环境）+ 指令：MQTT（broker 来自配网页面）
     * F407 的 USART2 统一帧由 uart_bridge 解析后按类型发布到 MQTT。
     */
    o431_mqtt_uplink_start(&s_cfg);
    o431_bridge_start();

    /* 抓帧和发送都放到 APP CPU(1)，把 PRO CPU(0) 留给 Wi-Fi/LWIP */
    xTaskCreatePinnedToCore(capture_task, "cam_capture", CAPTURE_TASK_STACK, NULL, 5, NULL, 1);
    xTaskCreatePinnedToCore(send_task, "cam_send", SEND_TASK_STACK, NULL, 6, NULL, 1);

    /* app_main 只负责每 2 秒打印一次统计 */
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
