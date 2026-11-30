/*
 * 有源蜂鸣器驱动实现。电路与极性见 buzzer.h。
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <buzzer.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(o431_buzzer, CONFIG_LOG_DEFAULT_LEVEL);

namespace o431::buzzer {

int Buzzer::init()
{
	if (!gpio_is_ready_dt(&gpio_)) {
		LOG_ERR("buzzer gpio not ready");
		return -ENODEV;
	}

	/* 输出低（N-MOS 截止），上电不响 */
	int ret = gpio_pin_configure_dt(&gpio_, GPIO_OUTPUT_INACTIVE);

	if (ret != 0) {
		LOG_ERR("buzzer gpio config failed (%d)", ret);
		return ret;
	}

	on_ = false;
	return 0;
}

void Buzzer::set(bool on)
{
	on_ = on;
	(void)gpio_pin_set_dt(&gpio_, on ? 1 : 0);
}

Buzzer &defaultBuzzer()
{
	static Buzzer buzzer;

	return buzzer;
}

} /* namespace o431::buzzer */
