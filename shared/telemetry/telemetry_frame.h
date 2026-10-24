/*
 * O431 统一遥测帧格式 —— 设备 ↔ 后端唯一权威定义
 *
 * 本文件同时被三处使用，改这里就必须三处一起编译验证：
 *   1) STM32 固件（F407 组帧，C++）
 *   2) ESP32 固件（UART 收帧、转发，C）
 *   3) shared/telemetry/test_telemetry_frame.cc（主机端交叉校验）
 *
 * 与 O431_backend/models/TelemetryFrame.h 逐字节一致：
 *
 *   偏移  长度  字段
 *   0     1     魔数 'O' (0x4F)
 *   1     1     版本 0x01
 *   2     1     类型  0x01=视频JPEG  0x02=热成像  0x03=环境
 *   3     1     标志（保留，填 0）
 *   4     2     会话ID u16 小端
 *   6     4     时间戳 ms u32 小端（设备单调时钟）
 *   10    2     负载长度 u16 小端
 *   12    N     负载
 *   12+N  1     校验和（第 0..11+N 字节的 XOR）
 *
 * 负载：
 *   热成像（0x02）：32x24 = 768 个 int16 **大端**，单位 0.01 °C，行优先，共 1536 字节；
 *                   无效像素 0xCAA6。
 *   环境  （0x03）：o431_env_payload_t，12 字节，小端。
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef O431_TELEMETRY_FRAME_H_
#define O431_TELEMETRY_FRAME_H_

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define O431_FRAME_MAGIC       0x4F
#define O431_FRAME_VERSION     0x01
#define O431_FRAME_HEADER_LEN  12u
#define O431_FRAME_OVERHEAD    (O431_FRAME_HEADER_LEN + 1u)

#define O431_FRAME_TYPE_VIDEO   0x01
#define O431_FRAME_TYPE_THERMAL 0x02
#define O431_FRAME_TYPE_ENV     0x03

#define O431_THERMAL_COLS   32
#define O431_THERMAL_ROWS   24
#define O431_THERMAL_PIXELS (O431_THERMAL_COLS * O431_THERMAL_ROWS)
#define O431_THERMAL_BYTES  (O431_THERMAL_PIXELS * 2)   /* 1536 */

#define O431_ENV_BYTES   12u
#define O431_THERMAL_INVALID_RAW 0xCAA6

/* 这条 UART/WS 链路只走热成像和环境帧，负载上限按热成像帧算（后端本身允许到 64KB） */
#define O431_FRAME_MAX_PAYLOAD 1536u

/* 环境数据负载（后端 ThermalService 按同样的布局解析） */
typedef struct __attribute__((packed)) {
	int16_t  temp_centi;      /* 温度 x100 */
	uint16_t humidity_centi;  /* 湿度 x100 */
	uint16_t gas_raw;         /* MQ 系列原始 ADC（未接时填 0） */
	uint8_t  buzzer;          /* 蜂鸣器状态 0/1 */
	uint8_t  reserved[5];
} o431_env_payload_t;

static inline void o431_wr_u16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)(v & 0xFF);
	p[1] = (uint8_t)((v >> 8) & 0xFF);
}

static inline void o431_wr_u32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v & 0xFF);
	p[1] = (uint8_t)((v >> 8) & 0xFF);
	p[2] = (uint8_t)((v >> 16) & 0xFF);
	p[3] = (uint8_t)((v >> 24) & 0xFF);
}

static inline uint16_t o431_rd_u16(const uint8_t *p)
{
	return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static inline uint32_t o431_rd_u32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline uint8_t o431_frame_checksum(const uint8_t *p, size_t n)
{
	uint8_t x = 0;
	for (size_t i = 0; i < n; ++i) {
		x ^= p[i];
	}
	return x;
}

/*
 * 组一帧写入 out，返回帧总长度；cap 不够或负载超限返回 0。
 */
static inline size_t o431_build_frame(uint8_t *out, size_t cap, uint8_t type, uint8_t flags,
				      uint16_t session, uint32_t ts_ms,
				      const void *payload, size_t payload_len)
{
	const size_t total = O431_FRAME_OVERHEAD + payload_len;

	if (out == NULL || payload_len > O431_FRAME_MAX_PAYLOAD || total > cap) {
		return 0;
	}

	out[0] = O431_FRAME_MAGIC;
	out[1] = O431_FRAME_VERSION;
	out[2] = type;
	out[3] = flags;
	o431_wr_u16(out + 4, session);
	o431_wr_u32(out + 6, ts_ms);
	o431_wr_u16(out + 10, (uint16_t)payload_len);
	if (payload_len != 0u && payload != NULL) {
		memcpy(out + O431_FRAME_HEADER_LEN, payload, payload_len);
	}
	out[O431_FRAME_HEADER_LEN + payload_len] =
		o431_frame_checksum(out, O431_FRAME_HEADER_LEN + payload_len);

	return total;
}

/*
 * 扫描一个完整帧（收流端用，自带数字节重同步）：
 *   > 0 : 从 buf[0] 起有一个完整合法帧，返回帧总长度
 *   = 0 : 数据还不够，等更多字节
 *   < 0 : 起始字节不是合法帧头 / 校验和错，调用方丢 1 字节重试
 */
static inline int o431_frame_scan(const uint8_t *buf, size_t avail)
{
	if (avail < 1u) {
		return 0;
	}
	if (buf[0] != O431_FRAME_MAGIC) {
		return -1;
	}
	if (avail < O431_FRAME_HEADER_LEN) {
		return 0;
	}
	if (buf[1] != O431_FRAME_VERSION) {
		return -1;
	}

	const uint16_t plen = o431_rd_u16(buf + 10);

	if (plen > O431_FRAME_MAX_PAYLOAD) {
		return -1;
	}

	const size_t total = O431_FRAME_HEADER_LEN + (size_t)plen + 1u;

	if (avail < total) {
		return 0;
	}
	if (o431_frame_checksum(buf, O431_FRAME_HEADER_LEN + plen) != buf[total - 1u]) {
		return -1;
	}

	return (int)total;
}

#ifdef __cplusplus
}
#endif

#endif /* O431_TELEMETRY_FRAME_H_ */
