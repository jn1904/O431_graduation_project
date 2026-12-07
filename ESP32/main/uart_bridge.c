#include "uart_bridge.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "driver/uart.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "mqtt_uplink.h"
#include "telemetry_frame.h"

static const char *TAG = "o431_bridge";

// 板间 UART：GPIO13(RX2) <-- F407 USART2_TX(PD5)，GPIO14(TX2) --> F407 USART2_RX(PD6)，460800 8N1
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

// 收流缓冲：最长帧 1549 字节，留余量
static uint8_t s_rx[O431_FRAME_OVERHEAD + O431_FRAME_MAX_PAYLOAD + 64];

// 会话号由网关维护：时间戳回跳说明 F407 重启过
static uint16_t s_session = 1;
static uint32_t s_last_ts;
static bool s_have_ts;
static bool s_session_changed;

static SemaphoreHandle_t s_tx_lock;
static uint16_t s_cmd_seq;
static uint32_t s_last_time_sent_s;

// 把会话号写回帧头并差分更新校验和
static void patch_session(uint8_t *frame, size_t total)
{
    const uint32_t ts = o431_rd_u32(frame + 6);

    if (s_have_ts && (ts + 2000u < s_last_ts)) {
        s_session++;
        s_session_changed = true;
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

// 发送下行指令（统一帧 0x04），返回序号
int o431_bridge_send_cmd(uint8_t opcode, int32_t arg0, int32_t arg1)
{
    if (s_tx_lock == NULL) {
        return -1;
    }

    uint8_t frame[O431_FRAME_OVERHEAD + sizeof(o431_cmd_payload_t)];
    o431_cmd_payload_t cmd;
    int written;

    xSemaphoreTake(s_tx_lock, portMAX_DELAY);

    cmd.seq = ++s_cmd_seq;
    cmd.opcode = opcode;
    cmd.flags = 0;
    cmd.arg0 = arg0;
    cmd.arg1 = arg1;

    const size_t n = o431_build_frame(frame, sizeof(frame), O431_FRAME_TYPE_CMD, 0, 0,
                                      (uint32_t)(esp_timer_get_time() / 1000), &cmd,
                                      sizeof(cmd));
    written = (n == 0u)
                  ? -1
                  : uart_write_bytes(BRIDGE_UART_PORT, (const char *)frame, n);

    xSemaphoreGive(s_tx_lock);

    if (n == 0u || written != (int)n) {
        ESP_LOGW(TAG, "下行指令发送失败: op=0x%02x written=%d/%u", opcode, written,
                 (unsigned)n);
        return -1;
    }

    ESP_LOGI(TAG, "下行指令: op=0x%02x arg0=%ld arg1=%ld seq=%u", opcode, (long)arg0,
             (long)arg1, (unsigned)cmd.seq);
    return (int)cmd.seq;
}

// 把已同步的 NTP 时间发给 STM32 校时
bool o431_bridge_send_time(void)
{
    const time_t now = time(NULL);

    if (now < (time_t)1577836800) {
        return false;
    }

    return o431_bridge_send_cmd(O431_CMD_SET_TIME, (int32_t)now, O431_TZ_OFFSET_MIN) > 0;
}

// 遥测桥任务：收 UART 字节流、切帧、补会话号、发 MQTT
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

        if (rx_len >= sizeof(s_rx)) {
            memmove(s_rx, s_rx + 1, rx_len - 1);
            rx_len--;
            resync++;
        }

        size_t off = 0;

        while (off < rx_len) {
            const int total = o431_frame_scan(s_rx + off, rx_len - off);

            if (total == 0) {
                break;
            }
            if (total < 0) {
                off++;
                resync++;
                continue;
            }

            uint8_t *frame = s_rx + off;
            const uint8_t type = frame[2];
            const uint16_t plen = o431_rd_u16(frame + 10);

            if (type == O431_FRAME_TYPE_ACK && plen == sizeof(o431_ack_payload_t)) {
                o431_ack_payload_t ack;

                memcpy(&ack, frame + O431_FRAME_HEADER_LEN, sizeof(ack));
                o431_mqtt_publish_stm32_ack(ack.seq, ack.opcode, ack.status, ack.value0,
                                            ack.value1);
                off += (size_t)total;
                continue;
            }

            patch_session(frame, (size_t)total);
            frames++;

            if (o431_mqtt_publish_frame(type, frame, (size_t)total) == 0) {
                sent++;
            } else {
                failures++;
            }
            off += (size_t)total;
        }

        if (off > 0u) {
            memmove(s_rx, s_rx + off, rx_len - off);
            rx_len -= off;
        }

        const time_t now_s = time(NULL);

        if (now_s >= (time_t)1577836800) {
            const uint32_t sec = (uint32_t)now_s;

            if (s_session_changed || s_last_time_sent_s == 0 ||
                sec - s_last_time_sent_s >= 600u) {
                if (o431_bridge_send_time()) {
                    s_session_changed = false;
                    s_last_time_sent_s = sec;
                }
            }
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

// 启动遥测桥任务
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

    if (s_tx_lock == NULL) {
        s_tx_lock = xSemaphoreCreateMutex();
        if (s_tx_lock == NULL) {
            ESP_LOGE(TAG, "创建 UART 发送锁失败");
            return;
        }
    }

    if (xTaskCreatePinnedToCore(bridge_task, "tel_bridge", BRIDGE_TASK_STACK, NULL,
                                BRIDGE_TASK_PRIO, NULL, BRIDGE_TASK_CORE) != pdPASS) {
        ESP_LOGE(TAG, "创建遥测桥任务失败");
        return;
    }

    ESP_LOGI(TAG, "遥测桥已启动: UART2 RX=GPIO%d TX=GPIO%d @%d 8N1 -> MQTT", BRIDGE_PIN_RX,
             BRIDGE_PIN_TX, BRIDGE_BAUD);
}
