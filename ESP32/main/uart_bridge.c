#include "uart_bridge.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "driver/uart.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "mqtt_uplink.h"
#include "telemetry_frame.h"

static const char *TAG = "o431_bridge";

/* ---------------- 板间 UART ----------------
 *
 * ESP32 侧避开 GPIO0/5/18~23/25~27/32/34~39（相机）、GPIO12（flash 电压选择）、
 * GPIO15（启动 strapping），选 GPIO13/14（ESP32-CAM 排针有引出）：
 *
 *   ESP32 GPIO13 (RX2) <-- F407 USART2_TX (PD5)
 *   ESP32 GPIO14 (TX2) --> F407 USART2_RX (PD6)
 */
#define BRIDGE_UART_PORT    UART_NUM_2
#define BRIDGE_PIN_RX       13
#define BRIDGE_PIN_TX       14
#define BRIDGE_BAUD         460800
#define BRIDGE_RX_BUF       4096
#define BRIDGE_TASK_STACK   6144
#define BRIDGE_TASK_PRIO    4
#define BRIDGE_TASK_CORE    1
#define BRIDGE_READ_MS      100
#define BRIDGE_STATS_MS     5000

/* 收流缓冲：最长帧 1549 字节，留余量 */
static uint8_t s_rx[O431_FRAME_OVERHEAD + O431_FRAME_MAX_PAYLOAD + 64];

/* 会话号由网关维护（F407 只填 0）：时间戳明显回跳说明它重启过了 */
static uint16_t s_session = 1;
static uint32_t s_last_ts;
static bool s_have_ts;

/*
 * 把会话号写回帧头并差分更新校验和（校验和是 XOR，只有 2 个字节变了）。
 */
static void patch_session(uint8_t *frame, size_t total)
{
    const uint32_t ts = o431_rd_u32(frame + 6);

    if (s_have_ts && (ts + 2000u < s_last_ts)) {
        s_session++;
        ESP_LOGW(TAG, "F407 时间戳回跳 %u -> %u，会话号切到 %u", (unsigned)s_last_ts,
                 (unsigned)ts, (unsigned)s_session);
    }
    s_have_ts = true;
    s_last_ts = ts;

    const uint8_t old0 = frame[4];
    const uint8_t old1 = frame[5];

    frame[4] = (uint8_t)(s_session & 0xFFu);
    frame[5] = (uint8_t)((s_session >> 8) & 0xFFu);
    frame[total - 1] ^= (uint8_t)(old0 ^ old1 ^ frame[4] ^ frame[5]);
}

static void bridge_task(void *arg)
{
    (void)arg;

    size_t rx_len = 0;
    uint32_t frames = 0;
    uint32_t sent = 0;
    uint32_t resync = 0;
    uint32_t failures = 0;
    int64_t win = esp_timer_get_time();

    for (;;) {
        const int n = uart_read_bytes(BRIDGE_UART_PORT, s_rx + rx_len,
                                      sizeof(s_rx) - rx_len, pdMS_TO_TICKS(BRIDGE_READ_MS));

        if (n > 0) {
            rx_len += (size_t)n;
        }

        /* 按协议切帧：合法就补会话号并发布；不合法丢 1 字节重新同步 */
        size_t off = 0;

        while (off < rx_len) {
            const int total = o431_frame_scan(s_rx + off, rx_len - off);

            if (total == 0) {
                break; /* 数据不够，等下一轮 */
            }
            if (total < 0) {
                off++;
                resync++;
                continue;
            }

            uint8_t *frame = s_rx + off;

            patch_session(frame, (size_t)total);
            frames++;

            if (o431_mqtt_publish_frame(frame[2], frame, (size_t)total) == 0) {
                sent++;
            } else {
                failures++; /* broker 未连上或发送队列满：直接丢，热成像可丢 */
            }
            off += (size_t)total;
        }

        if (off > 0u) {
            memmove(s_rx, s_rx + off, rx_len - off);
            rx_len -= off;
        }

        const int64_t now = esp_timer_get_time();

        if (now - win >= (int64_t)BRIDGE_STATS_MS * 1000) {
            ESP_LOGI(TAG, "遥测: 收 %u 帧 / MQTT 发 %u / 重同步 %u / 失败 %u，MQTT %s",
                     (unsigned)frames, (unsigned)sent, (unsigned)resync,
                     (unsigned)failures, o431_mqtt_connected() ? "在线" : "断开");
            frames = 0;
            sent = 0;
            resync = 0;
            failures = 0;
            win = now;
        }
    }
}

void o431_bridge_start(void)
{
    const uart_config_t cfg = {
        .baud_rate = BRIDGE_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };

    ESP_ERROR_CHECK(uart_driver_install(BRIDGE_UART_PORT, BRIDGE_RX_BUF, 0, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(BRIDGE_UART_PORT, &cfg));
    ESP_ERROR_CHECK(uart_set_pin(BRIDGE_UART_PORT, BRIDGE_PIN_TX, BRIDGE_PIN_RX,
                                 UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));

    if (xTaskCreatePinnedToCore(bridge_task, "tel_bridge", BRIDGE_TASK_STACK, NULL,
                                BRIDGE_TASK_PRIO, NULL, BRIDGE_TASK_CORE) != pdPASS) {
        ESP_LOGE(TAG, "创建遥测桥任务失败");
        return;
    }

    ESP_LOGI(TAG, "遥测桥已启动: UART2 RX=GPIO%d TX=GPIO%d @%d 8N1 -> MQTT", BRIDGE_PIN_RX,
             BRIDGE_PIN_TX, BRIDGE_BAUD);
}
