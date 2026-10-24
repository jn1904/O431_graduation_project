/*
 * 遥测桥实现（见 uart_bridge.h）
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "uart_bridge.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "driver/uart.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "telemetry_frame.h"
#include "ws_client.h"

static const char *TAG = "o431_bridge";

/* ---------------- 板间 UART ----------------
 *
 * ESP32 侧要避开：GPIO0/5/18~23/25~27/32/34~39（相机）、GPIO12（flash 电压
 * 选择，上电不能拉高）、GPIO15（启动 strapping）。选 GPIO13/14（ESP32-CAM
 * 排针上有引出，且没有 strapping 约束）：
 *
 *   ESP32 GPIO13 (RX2) <-- F407 USART2_TX (PD5)
 *   ESP32 GPIO14 (TX2) --> F407 USART2_RX (PD6)
 *
 * 460800 8N1：1549 字节的整帧约 34ms，对 2Hz 的热成像绰绰有余。
 */
#define BRIDGE_UART_PORT    UART_NUM_2
#define BRIDGE_PIN_RX       13
#define BRIDGE_PIN_TX       14
#define BRIDGE_BAUD         460800
#define BRIDGE_RX_BUF       4096
#define BRIDGE_TASK_STACK   16384   /* wss 握手要跑 mbedTLS */
#define BRIDGE_TASK_PRIO    4       /* 低于抓帧(5)/发送(6)，不抢相机的时间片 */
#define BRIDGE_TASK_CORE    1
#define BRIDGE_READ_MS      100
#define BRIDGE_RETRY_MAX_MS 15000
#define BRIDGE_STATS_MS     5000

/* 收流缓冲：最长帧 1549 字节，留余量 */
static uint8_t s_rx[O431_FRAME_OVERHEAD + O431_FRAME_MAX_PAYLOAD + 64];

/* 会话号由网关维护（F407 只填 0）：时间戳明显回跳说明它重启过了 */
static uint16_t s_session = 1;
static uint32_t s_last_ts;
static bool s_have_ts;

static char s_uri[256];
static ws_client_t *s_ws;
static int s_retry;

/* ------------------------------------------------------------------ */

/*
 * 从相机通道地址推导遥测通道地址：只换路径，scheme/host/port/query 原样保留。
 *   wss://test.o431.dpdns.org/api/camera/upload?token=t
 *   -> wss://test.o431.dpdns.org/api/telemetry/upload?token=t
 */
static bool derive_telemetry_uri(const char *camera, char *out, size_t cap)
{
	static const char kPath[] = "/api/telemetry/upload";
	const char *scheme_end;
	const char *host;
	const char *path;
	const char *query;
	size_t prefix_len;
	size_t qlen;
	size_t o;

	if (camera == NULL) {
		return false;
	}
	scheme_end = strstr(camera, "://");
	if (scheme_end == NULL) {
		return false;
	}
	host = scheme_end + 3;
	path = strchr(host, '/');
	if (path == NULL) {
		path = host + strlen(host);
	}
	query = strchr(path, '?');

	prefix_len = (size_t)(path - camera);
	qlen = (query != NULL) ? strlen(query) : 0u;

	if (prefix_len + sizeof(kPath) - 1u + qlen + 1u > cap) {
		return false;
	}

	memcpy(out, camera, prefix_len);
	o = prefix_len;
	memcpy(out + o, kPath, sizeof(kPath) - 1u);
	o += sizeof(kPath) - 1u;
	if (qlen != 0u) {
		memcpy(out + o, query, qlen);
		o += qlen;
	}
	out[o] = '\0';

	return true;
}

/*
 * 把会话号写回帧头并差分更新校验和（校验和是 XOR，只有 2 个字节变了）。
 */
static void patch_session(uint8_t *frame, size_t total)
{
	const uint32_t ts = o431_rd_u32(frame + 6);

	if (s_have_ts && (ts + 2000u < s_last_ts)) {
		s_session++;
		ESP_LOGW(TAG, "F407 时间戳回跳 %u -> %u，会话号切到 %u",
			 (unsigned)s_last_ts, (unsigned)ts, (unsigned)s_session);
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
	uint32_t dropped = 0;
	uint32_t errors = 0;
	int64_t win = esp_timer_get_time();

	for (;;) {
		/* 先保证通道是通的；连不上就退避重试（期间的帧直接丢，热成像可丢） */
		if (!ws_is_connected(s_ws)) {
			if (s_ws != NULL) {
				ws_close(s_ws);
				s_ws = NULL;
			}
			s_ws = ws_connect(s_uri, 8000);
			if (s_ws == NULL) {
				int shift = (s_retry > 4) ? 4 : s_retry;
				uint32_t delay = 1000u << shift;

				s_retry++;
				if (delay > BRIDGE_RETRY_MAX_MS) {
					delay = BRIDGE_RETRY_MAX_MS;
				}
				ESP_LOGW(TAG, "遥测通道连接失败（第 %d 次），%u ms 后重试",
					 s_retry, (unsigned)delay);
				vTaskDelay(pdMS_TO_TICKS(delay));
				continue;
			}
			s_retry = 0;
			ESP_LOGI(TAG, "遥测通道已连接: %s", s_uri);
		}

		int n = uart_read_bytes(BRIDGE_UART_PORT, s_rx + rx_len,
					sizeof(s_rx) - rx_len, pdMS_TO_TICKS(BRIDGE_READ_MS));
		if (n > 0) {
			rx_len += (size_t)n;
		}

		/* 按协议切帧：合法就转发，不合法就丢 1 字节重新同步 */
		size_t off = 0;

		while (off < rx_len) {
			const int total = o431_frame_scan(s_rx + off, rx_len - off);

			if (total == 0) {
				break;      /* 数据不够，等下轮 */
			}
			if (total < 0) {
				off++;
				dropped++;
				continue;
			}

			uint8_t *frame = s_rx + off;

			patch_session(frame, (size_t)total);
			frames++;

			if (ws_send_bin(s_ws, frame, (size_t)total) == 0) {
				sent++;
			} else {
				errors++;
				ws_close(s_ws);
				s_ws = NULL;
			}
			off += (size_t)total;
		}

		if (off > 0u) {
			memmove(s_rx, s_rx + off, rx_len - off);
			rx_len -= off;
		}

		const int64_t now = esp_timer_get_time();

		if (now - win >= (int64_t)BRIDGE_STATS_MS * 1000) {
			ESP_LOGI(TAG, "遥测: 收 %u 帧 / 发 %u / 丢 %u / 错 %u，通道%s",
				 (unsigned)frames, (unsigned)sent, (unsigned)dropped,
				 (unsigned)errors, ws_is_connected(s_ws) ? "在线" : "断开");
			frames = 0;
			sent = 0;
			dropped = 0;
			errors = 0;
			win = now;
		}
	}
}

void o431_bridge_start(const char *camera_ws_uri)
{
	if (!derive_telemetry_uri(camera_ws_uri, s_uri, sizeof(s_uri))) {
		ESP_LOGW(TAG, "无法从相机地址推导遥测地址（%s），遥测桥不启动",
			 camera_ws_uri != NULL ? camera_ws_uri : "(null)");
		return;
	}
	if (strchr(camera_ws_uri, '?') == NULL) {
		ESP_LOGW(TAG, "相机地址里没有 token，遥测通道会被后端拒绝");
	}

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

	ESP_LOGI(TAG, "遥测桥已启动: UART2 RX=GPIO%d TX=GPIO%d @%d 8N1 → %s",
		 BRIDGE_PIN_RX, BRIDGE_PIN_TX, BRIDGE_BAUD, s_uri);
}
