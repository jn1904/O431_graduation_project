// 有源蜂鸣器驱动（载板 v1 SCH-07，PD12 高电平经 AO3400A 导通，低电平由 R10 下拉保证不响）
// SPDX-License-Identifier: Apache-2.0

#ifndef O431_BUZZER_H_
#define O431_BUZZER_H_

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>

namespace o431::buzzer {

class Buzzer {
public:
	// 配置 PD12 为输出并保持关闭
	int init();

	void set(bool on);

	bool isOn() const
	{
		return on_;
	}

private:
	const struct gpio_dt_spec gpio_ =
		GPIO_DT_SPEC_GET(DT_PATH(zephyr_user), buzzer_gpios);
	bool on_ = false;
};

// 全局单例（绑定 devicetree zephyr,user 的 buzzer-gpios）
Buzzer &defaultBuzzer();

} // namespace o431::buzzer

#endif // O431_BUZZER_H_
