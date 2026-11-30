/*
 * USART2 遥测链路实现（见 telemetry.h）
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <telemetry.h>

#include <zephyr/kernel.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/logging/log.h>
#ifdef CONFIG_SHELL
#include <zephyr/shell/shell.h>
#endif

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

/*
 * 阻塞发送：uart_poll_out 逐字节推 FIFO。
 * 不用 uart_tx()——那是异步 API（需要 CONFIG_UART_ASYNC_API），本工程没开；
 * 460800 下一帧 1549 字节约 27ms，热成像帧在采样线程里发、环境帧 25 字节约 0.5ms，
 * 都可以接受。
 */
int Link::writeFrame(size_t len)
{
	for (size_t i = 0; i < len; ++i) {
		uart_poll_out(uart_, tx_[i]);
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

#ifdef CONFIG_SHELL
/*
 * 串口链路自检：不依赖任何传感器，直接经 USART2 发一帧环境数据。
 * 用法（USART1 控制台）：tel_test
 *   ESP32 侧 "遥测: 收 N 帧" 增长 -> UART 物理链路正常，问题在传感器；
 *   仍为 0 -> 查 JP1/JP2 跳线、PD5->GPIO13 接线、共地、波特率。
 */
static int cmd_tel_test(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);

	o431::telemetry::EnvSample env{};

	env.temp_centi = 2350;
	env.humidity_centi = 5512;
	env.gas_raw = 1000;
	env.buzzer = 0;
	env.valid = true;

	const int ret = o431::telemetry::defaultLink().sendEnv(
		env, static_cast<uint32_t>(k_uptime_get()));

	if (ret == 0) {
		shell_print(sh, "test env frame sent over USART2 (25 bytes)");
		return 0;
	}

	shell_error(sh, "sendEnv failed: %d", ret);
	return ret;
}

SHELL_CMD_REGISTER(tel_test, NULL, "Send one test env frame over USART2", cmd_tel_test);
#endif /* CONFIG_SHELL */
