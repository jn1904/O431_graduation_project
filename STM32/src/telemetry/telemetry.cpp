// USART2 遥测链路实现（见 telemetry.h）
// SPDX-License-Identifier: Apache-2.0

#include <telemetry.h>

#include <zephyr/kernel.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/ring_buffer.h>
#ifdef CONFIG_SHELL
#include <zephyr/shell/shell.h>
#endif

LOG_MODULE_REGISTER(o431_telemetry, CONFIG_DISPLAY_LOG_LEVEL);

namespace o431::telemetry {
namespace {

const struct device *const kUart = DEVICE_DT_GET(DT_NODELABEL(usart2));

// 下行指令接收：中断 -> 环形缓冲 -> 解析线程
RING_BUF_DECLARE(g_rx_ring, 512);
K_THREAD_STACK_DEFINE(g_rx_stack, 2048);
struct k_thread g_rx_thread_data;
CommandHandler g_cmd_handler;

// UART RX 中断：把 FIFO 字节灌进环形缓冲
void uartRxIsr(const struct device *dev, void *)
{
	uint8_t buf[32];

	while (true) {
		uart_irq_update(dev);
		if (!uart_irq_rx_ready(dev)) {
			break;
		}

		const int n = uart_fifo_read(dev, buf, sizeof(buf));

		if (n <= 0) {
			break;
		}
		(void)ring_buf_put(&g_rx_ring, buf, static_cast<size_t>(n));
	}
}

// 解析线程：从环形缓冲里扫帧，命中 CMD 就回调处理
void rxThread(void *, void *, void *)
{
	// 下行只有 CMD（12 字节负载），留一点余量即可
	uint8_t frame[O431_FRAME_OVERHEAD + sizeof(o431_cmd_payload_t) + 8];
	size_t len = 0;

	while (true) {
		uint8_t byte;
		bool got = false;

		while (ring_buf_get(&g_rx_ring, &byte, 1) == 1) {
			got = true;

			if (len >= sizeof(frame)) {
				memmove(frame, frame + 1, len - 1);
				--len;
			}
			frame[len++] = byte;

			int total = o431_frame_scan(frame, len);
			if (total < 0) {
				// 不是合法帧头：丢 1 字节重新同步
				memmove(frame, frame + 1, len - 1);
				--len;
				continue;
			}
			if (total == 0) {
				continue; // 等更多字节
			}

			const uint16_t plen = o431_rd_u16(frame + 10);

			if (frame[2] == O431_FRAME_TYPE_CMD &&
			    plen == sizeof(o431_cmd_payload_t)) {
				o431_cmd_payload_t cmd;

				memcpy(&cmd, frame + O431_FRAME_HEADER_LEN, sizeof(cmd));
				if (g_cmd_handler != nullptr) {
					g_cmd_handler(cmd);
				}
			}

			memmove(frame, frame + total, len - static_cast<size_t>(total));
			len -= static_cast<size_t>(total);
		}

		if (!got) {
			k_msleep(20);
		}
	}
}

// 发送串行化：sendThermal/sendEnv/sendAck 共用 tx_ 缓冲和 UART，持锁整体组帧+发送
K_MUTEX_DEFINE(g_tx_lock);

} // namespace

int Link::init()
{
	if (uart_ == nullptr || !device_is_ready(uart_)) {
		LOG_ERR("USART2 telemetry uart not ready");
		return -ENODEV;
	}

	return 0;
}

int Link::startRx(CommandHandler handler)
{
	if (uart_ == nullptr || !device_is_ready(uart_)) {
		LOG_ERR("USART2 RX uart not ready");
		return -ENODEV;
	}

	g_cmd_handler = handler;
	ring_buf_reset(&g_rx_ring);

	(void)uart_irq_rx_disable(uart_);

	const int ret = uart_irq_callback_user_data_set(uart_, uartRxIsr, nullptr);

	if (ret != 0) {
		LOG_ERR("USART2 RX callback setup failed (%d)", ret);
		return ret;
	}

	uart_irq_rx_enable(uart_);

	k_thread_create(&g_rx_thread_data, g_rx_stack, K_THREAD_STACK_SIZEOF(g_rx_stack),
			rxThread, nullptr, nullptr, nullptr, 5, 0, K_NO_WAIT);
	k_thread_name_set(&g_rx_thread_data, "tel_rx");

	return 0;
}

// 阻塞发送：uart_poll_out 逐字节推 FIFO（未开 CONFIG_UART_ASYNC_API）
int Link::writeFrame(size_t len)
{
	for (size_t i = 0; i < len; ++i) {
		uart_poll_out(uart_, tx_[i]);
	}

	return 0;
}

int Link::sendThermal(const mlx90642::Frame &frame, uint32_t ts_ms)
{
	// 与 sendEnv/sendAck 共用 tx_ 和 UART，整段（组帧 + 阻塞发送）必须持锁
	k_mutex_lock(&g_tx_lock, K_FOREVER);

	// MLX 原始值 0.02°C/LSB，后端 0.01°C 定点 = raw*2；无效像素保持 0xCAA6 不乘 2
	for (size_t i = 0; i < O431_THERMAL_PIXELS; ++i) {
		int16_t v;

		if (frame.valid(i)) {
			v = frame.hundredths(i);
		} else {
			v = static_cast<int16_t>(O431_THERMAL_INVALID_RAW);
		}
		payload_[2 * i] = static_cast<uint8_t>((v >> 8) & 0xFF); // 大端
		payload_[2 * i + 1] = static_cast<uint8_t>(v & 0xFF);
	}

	// 会话 ID 留 0，ESP32 网关回填
	const size_t n = o431_build_frame(tx_, sizeof(tx_), O431_FRAME_TYPE_THERMAL, 0, 0, ts_ms,
					  payload_, O431_THERMAL_BYTES);
	int ret;

	if (n == 0u) {
		ret = -ENOMEM;
	} else {
		ret = writeFrame(n);
	}

	k_mutex_unlock(&g_tx_lock);

	return ret;
}

int Link::sendEnv(const EnvSample &env, uint32_t ts_ms)
{
	if (!env.valid) {
		return -EINVAL;
	}

	// 与 sendThermal/sendAck 共用 tx_ 和 UART，整段（组帧 + 发送）必须持锁
	k_mutex_lock(&g_tx_lock, K_FOREVER);

	o431_env_payload_t p{};

	p.temp_centi = env.temp_centi;
	p.humidity_centi = env.humidity_centi;
	p.gas_raw = env.gas_raw;
	p.buzzer = env.buzzer;
	p.reserved[0] = env.alarm_state;
	p.reserved[1] = env.gas_valid ? 0 : 1;   // 0 兼容旧固件：默认视为有效
	p.reserved[2] = env.gas_digital ? 1 : 0;

	const size_t n = o431_build_frame(tx_, sizeof(tx_), O431_FRAME_TYPE_ENV, 0, 0, ts_ms,
					  &p, sizeof(p));

	const int ret = (n == 0u) ? -ENOMEM : writeFrame(n);

	k_mutex_unlock(&g_tx_lock);

	return ret;
}

int Link::sendAck(const o431_ack_payload_t &ack, uint32_t ts_ms)
{
	// 与遥测共用 tx_ 缓冲和 UART，必须持同一把锁
	k_mutex_lock(&g_tx_lock, K_FOREVER);

	const size_t n = o431_build_frame(tx_, sizeof(tx_), O431_FRAME_TYPE_ACK, 0, 0, ts_ms,
					  &ack, sizeof(ack));
	const int ret = (n == 0u) ? -ENOMEM : writeFrame(n);

	k_mutex_unlock(&g_tx_lock);

	return ret;
}

Link &defaultLink()
{
	static Link link(kUart);

	return link;
}

} // namespace o431::telemetry

#ifdef CONFIG_SHELL
// 串口链路自检：不经传感器直发一帧环境数据（USART1 控制台 tel_test）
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
#endif // CONFIG_SHELL
