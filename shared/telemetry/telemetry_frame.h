// SPDX-License-Identifier: Apache-2.0
// O431 统一遥测帧格式（设备↔后端唯一权威定义），帧布局见 .cache/comment-notes/shared-scripts.md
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
#define O431_FRAME_TYPE_CMD     0x04   /* ESP32 -> STM32 下行指令 */
#define O431_FRAME_TYPE_ACK     0x05   /* STM32 -> ESP32 指令回执 */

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
	uint8_t  buzzer;          /* 蜂鸣器实际输出 0/1（静音时为 0） */
	/* reserved 各字节含义（报警状态/气体无效/DO 模式）见 shared-scripts.md */
	uint8_t  reserved[5];
} o431_env_payload_t;

#define O431_ALARM_NONE  0
#define O431_ALARM_WARN  1
#define O431_ALARM_ALARM 2

/* ---------------- 下行指令 / 回执（ESP32 <-> STM32） ---------------- */

/* CMD 负载：12 字节 */
typedef struct __attribute__((packed)) {
	uint16_t seq;      /* 指令序号，ACK 原样带回 */
	uint8_t  opcode;
	uint8_t  flags;    /* 保留，填 0 */
	int32_t  arg0;
	int32_t  arg1;
} o431_cmd_payload_t;

/* ACK 负载：12 字节 */
typedef struct __attribute__((packed)) {
	uint16_t seq;
	uint8_t  opcode;
	uint8_t  status;   /* 0 = OK，其余见下 */
	int32_t  value0;
	int32_t  value1;
} o431_ack_payload_t;

#define O431_ACK_OK          0
#define O431_ACK_BAD_OPCODE  1
#define O431_ACK_BAD_ARG     2
#define O431_ACK_NOT_READY   3

/* opcode 定义 */
#define O431_CMD_SET_BODY_TEMP    0x01  /* arg0 = 低温 x100，arg1 = 高温 x100 */
#define O431_CMD_MANUAL_ALARM     0x02  /* arg0 = 1 开 / 0 关，arg1 = 持续秒 */
#define O431_CMD_SET_TIME         0x03  /* arg0 = UTC epoch 秒，arg1 = 时区分钟 */
#define O431_CMD_SET_BRIGHTNESS   0x04  /* arg0 = 0..100 */
#define O431_CMD_SET_THEME        0x05  /* arg0 = 0 浅色 / 1 深色 */
#define O431_CMD_BUZZER_TEST      0x06  /* arg0 = 持续秒（0 = 停止） */
#define O431_CMD_SET_RATE         0x07  /* arg0 = 热成像周期 ms，arg1 = 环境周期 ms */
#define O431_CMD_SET_GAS_MODE     0x08  /* arg0 = 0 AO / 1 DO，arg1 = 1 DO 低电平报警 */
#define O431_CMD_QUERY_SETTINGS   0x7F  /* ACK 带回当前设置 */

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

// 组一帧写入 out，返回帧总长度；cap 不够或负载超限返回 0。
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

// 扫描一个完整帧：>0 帧总长，=0 数据不够，<0 帧头/校验错丢 1 字节重试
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
