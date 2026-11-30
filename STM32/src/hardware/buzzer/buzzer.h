/*
 * 有源蜂鸣器（载板原理图 v1 · SCH-07）
 *
 * 接线：
 *   PD12（P1-34）→ R9 100Ω → Q1 AO3400A 栅极（R10 10k 下拉、D2 1N4148 续流）
 *   LS1 有源蜂鸣器：+ 接 +5V，− 接 Q1 漏极
 *
 * 极性：N-MOS 低边开关 —— **GPIO 高电平 = 响**（低电平由 R10 保证不响）。
 * 断网也能响，报警不依赖 ESP32-CAM / 后端。
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef O431_BUZZER_H_
#define O431_BUZZER_H_

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>

namespace o431::buzzer {

class Buzzer {
public:
	/* 配置 PD12 为输出并保持关闭 */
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

/* 全局单例（绑定 devicetree zephyr,user 的 buzzer-gpios） */
Buzzer &defaultBuzzer();

} /* namespace o431::buzzer */

#endif /* O431_BUZZER_H_ */
