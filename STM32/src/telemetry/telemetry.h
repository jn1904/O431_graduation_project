/*
 * USART2 遥测链路（F407 -> ESP32-CAM）
 *
 * 把热阵列帧和环境数据按 shared/telemetry/telemetry_frame.h 的统一格式
 * 打包后从 USART2（PD5 TX / PD6 RX）发给 ESP32-CAM；ESP32 再原样转到后端
 * 的 /api/telemetry/upload。
 *
 * 用法（两个调用点）：
 *   - 热阵列采样线程：读完一帧后调 sendThermal()
 *   - UI 定时器（2Hz）：拿到 AHT20 新数据后调 sendEnv()
 *
 * 会话 ID：这里固定填 0，由 ESP32 网关维护并回填（它才知道 F407 是否重启过，
 * 见 ESP32/main/uart_bridge.c）。
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef O431_TELEMETRY_H_
#define O431_TELEMETRY_H_

#include <stddef.h>
#include <stdint.h>

#include <zephyr/device.h>

#include <mlx90642.h>
#include <telemetry_frame.h>

namespace o431::telemetry {

/* USART2 波特率：一帧热成像 1549 字节，460800 下约 34ms */
constexpr uint32_t kBaudrate = 460800;

/* 一帧环境数据（12 字节负载） */
struct EnvSample {
	int16_t temp_centi;     /* °C x100 */
	uint16_t humidity_centi; /* %RH x100 */
	uint16_t gas_raw;       /* MQ 系列原始 ADC，未接时 0 */
	uint8_t buzzer;         /* 0/1 */
	bool valid;             /* false = 数据无效，不发送 */
};

class Link {
public:
	explicit Link(const struct device *uart) : uart_(uart)
	{
	}

	/* 检查 UART 设备是否就绪 */
	int init();

	/* 发一帧热成像（32x24，大端 int16，0.01°C；无效像素 0xCAA6） */
	int sendThermal(const mlx90642::Frame &frame, uint32_t ts_ms);

	/* 发一帧环境数据 */
	int sendEnv(const EnvSample &env, uint32_t ts_ms);

private:
	int writeFrame(size_t len);

	const struct device *uart_;
	uint8_t payload_[O431_THERMAL_BYTES]{};                      /* 热成像负载 */
	uint8_t tx_[O431_FRAME_OVERHEAD + O431_THERMAL_BYTES]{};      /* 整帧 */
};

/* 全局单例（绑定 devicetree 的 usart2） */
Link &defaultLink();

} /* namespace o431::telemetry */

#endif /* O431_TELEMETRY_H_ */
