/*
 * USART2 遥测链路实现（见 telemetry.h）
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <telemetry.h>

#include <zephyr/kernel.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(o431_telemetry, CONFIG_DISPLAY_LOG_LEVEL);

namespace o431::telemetry {
namespace {

const struct device *const kUart = DEVICE_DT_GET(DT_NODELABEL(usart2));

} /* namespace */

int Link::init()
{
	if (uart_ == nullptr || !device_is_ready(uart_)) {
		LOG_ERR("USART2 telemetry uart not ready");
		return -ENODEV;
	}

	return 0;
}

int Link::writeFrame(size_t len)
{
	size_t off = 0;

	while (off < len) {
		/* uart_tx 的 timeout 参数是毫秒（int32_t），不是 k_timeout_t */
		int n = uart_tx(uart_, tx_ + off, len - off, 200);

		if (n <= 0) {
			return -EIO;
		}
		off += (size_t)n;
	}

	return 0;
}

int Link::sendThermal(const mlx90642::Frame &frame, uint32_t ts_ms)
{
	/* MLX 原始值是 0.02°C/LSB，后端的 0.01°C 定点就是 raw*2；
	 * 无效像素必须保持 0xCAA6，不能乘 2。 */
	for (size_t i = 0; i < O431_THERMAL_PIXELS; ++i) {
		int16_t v;

		if (frame.valid(i)) {
			v = frame.hundredths(i);
		} else {
			v = static_cast<int16_t>(O431_THERMAL_INVALID_RAW);
		}
		payload_[2 * i] = static_cast<uint8_t>((v >> 8) & 0xFF); /* 大端 */
		payload_[2 * i + 1] = static_cast<uint8_t>(v & 0xFF);
	}

	/* 会话 ID 留 0，ESP32 网关回填 */
	const size_t n = o431_build_frame(tx_, sizeof(tx_), O431_FRAME_TYPE_THERMAL, 0, 0, ts_ms,
					  payload_, O431_THERMAL_BYTES);
	if (n == 0u) {
		return -ENOMEM;
	}

	return writeFrame(n);
}

int Link::sendEnv(const EnvSample &env, uint32_t ts_ms)
{
	if (!env.valid) {
		return -EINVAL;
	}

	o431_env_payload_t p{};

	p.temp_centi = env.temp_centi;
	p.humidity_centi = env.humidity_centi;
	p.gas_raw = env.gas_raw;
	p.buzzer = env.buzzer;

	const size_t n = o431_build_frame(tx_, sizeof(tx_), O431_FRAME_TYPE_ENV, 0, 0, ts_ms,
					  &p, sizeof(p));
	if (n == 0u) {
		return -ENOMEM;
	}

	return writeFrame(n);
}

Link &defaultLink()
{
	static Link link(kUart);

	return link;
}

} /* namespace o431::telemetry */
