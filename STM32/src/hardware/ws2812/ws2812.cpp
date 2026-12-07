// WS2812 状态灯实现（见 ws2812.h）
// SPDX-License-Identifier: Apache-2.0

#include <ws2812.h>

#include <string.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/led_strip.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(o431_ws2812, CONFIG_LED_STRIP_LOG_LEVEL);

namespace o431::ws2812 {

namespace {

const struct device *const kStrip = DEVICE_DT_GET(DT_NODELABEL(led_strip));

// 灯珠数量由 DT 的 chain-length 决定（当前载板是 4 颗模块）
constexpr size_t kPixelCount = DT_PROP(DT_NODELABEL(led_strip), chain_length);

struct led_rgb g_pixels[kPixelCount];
bool g_ready;
bool g_have_last;

// 所有灯珠写同一个颜色，一次 update 完成整条链
void apply(const struct led_rgb &pixel)
{
	if (!g_ready) {
		return;
	}

	struct led_rgb pixels[kPixelCount];

	for (size_t i = 0; i < kPixelCount; ++i) {
		pixels[i] = pixel;
	}

	if (g_have_last && memcmp(pixels, g_pixels, sizeof(pixels)) == 0) {
		return;
	}

	memcpy(g_pixels, pixels, sizeof(pixels));
	g_have_last = true;
	(void)led_strip_update_rgb(kStrip, g_pixels, kPixelCount);
}

// 2 秒一周期、亮度 8..64 的琥珀色呼吸
struct led_rgb breathingAmber(uint32_t now_ms)
{
	const uint32_t phase = now_ms % 2000U;
	const uint32_t k = (phase < 1000U) ? phase : 2000U - phase;
	const uint8_t level = static_cast<uint8_t>(8U + (k * 56U) / 1000U);

	return {level, static_cast<uint8_t>(level / 2U), 0};
}

} // namespace

int init()
{
	if (!device_is_ready(kStrip)) {
		LOG_ERR("led_strip %s is not ready", kStrip->name);
		return -ENODEV;
	}

	g_ready = true;
	g_have_last = false;
	apply({0, 0, 0});
	LOG_INF("WS2812 status LED ready on %s", kStrip->name);

	return 0;
}

void update(State state, uint32_t now_ms)
{
	switch (state) {
	case State::Normal:
		apply({0, 32, 0});
		break;
	case State::Warn:
		apply(breathingAmber(now_ms));
		break;
	case State::Alarm:
		// 500 ms 亮 / 500 ms 灭
		apply(((now_ms / 500U) % 2U) == 0U ? led_rgb{64, 0, 0} : led_rgb{0, 0, 0});
		break;
	case State::Off:
	default:
		apply({0, 0, 0});
		break;
	}
}

} // namespace o431::ws2812
