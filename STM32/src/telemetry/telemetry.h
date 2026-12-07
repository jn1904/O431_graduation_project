// USART2 遥测链路（F407 -> ESP32-CAM，统一帧格式打包热成像与环境数据）
// SPDX-License-Identifier: Apache-2.0

#ifndef O431_TELEMETRY_H_
#define O431_TELEMETRY_H_

#include <stddef.h>
#include <stdint.h>

#include <zephyr/device.h>

#include <mlx90642.h>
#include <telemetry_frame.h>

namespace o431::telemetry {

// USART2 波特率：一帧热成像 1549 字节，460800 下约 34ms
constexpr uint32_t kBaudrate = 460800;

// 一帧环境数据（12 字节负载）
struct EnvSample {
	int16_t temp_centi;      // °C x100
	uint16_t humidity_centi; // %RH x100
	uint16_t gas_raw;        // MQ 系列原始 ADC，未接时 0
	uint8_t buzzer;          // 蜂鸣器实际输出 0/1
	uint8_t alarm_state;     // O431_ALARM_NONE/WARN/ALARM（不受静音影响）
	uint8_t gas_valid;       // 气体数据有效 1/0
	uint8_t gas_digital;     // 气体输入 DO 模式 1/0
	bool valid;              // false = 数据无效，不发送
};

// 下行指令回调（在遥测 RX 线程里调用，不能阻塞太久）
using CommandHandler = void (*)(const o431_cmd_payload_t &cmd);

class Link {
public:
	explicit Link(const struct device *uart) : uart_(uart)
	{
	}

	// 检查 UART 设备是否就绪
	int init();

	// 启动 USART2 中断接收 + 指令解析线程（ESP32 -> STM32）
	int startRx(CommandHandler handler);

	// 发一帧热成像（32x24，大端 int16，0.01°C；无效像素 0xCAA6）
	int sendThermal(const mlx90642::Frame &frame, uint32_t ts_ms);

	// 发一帧环境数据
	int sendEnv(const EnvSample &env, uint32_t ts_ms);

	// 回执（STM32 -> ESP32）
	int sendAck(const o431_ack_payload_t &ack, uint32_t ts_ms);

private:
	int writeFrame(size_t len);

	const struct device *uart_;
	uint8_t payload_[O431_THERMAL_BYTES]{};                 // 热成像负载
	uint8_t tx_[O431_FRAME_OVERHEAD + O431_THERMAL_BYTES]{}; // 整帧
};

// 全局单例（绑定 devicetree 的 usart2）
Link &defaultLink();

} // namespace o431::telemetry

#endif // O431_TELEMETRY_H_
