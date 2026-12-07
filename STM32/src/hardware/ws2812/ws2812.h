// WS2812 状态灯（载板 4 颗模块，PB15 / SPI2 MOSI 单线数据）
// SPDX-License-Identifier: Apache-2.0

#ifndef O431_WS2812_H_
#define O431_WS2812_H_

#include <stdint.h>

namespace o431::ws2812 {

// 颜色语义与仪表盘气体状态一致：Normal 绿、Warn 琥珀呼吸、Alarm 红闪、Off 熄灭
enum class State {
	Off,
	Normal,
	Warn,
	Alarm,
};

// 检查 led_strip 设备是否就绪并先熄灭灯
int init();

// 按状态更新颜色；now_ms 用 k_uptime_get() 的毫秒值
void update(State state, uint32_t now_ms);

} // namespace o431::ws2812

#endif // O431_WS2812_H_
