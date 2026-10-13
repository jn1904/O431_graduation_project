/*
 * Sitronix ST7789V / ST7789V2 面板驱动实现（2.0 寸 240x320 屏）。
 *
 * 寄存器级初始化在 devicetree + Zephyr 的 st7789v 驱动里，这里负责面板在
 * 本工程里的其余部分：就绪检查、blanking、背光、命令直通。详见 st7789.h。
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <st7789.h>

#include <zephyr/devicetree.h>
#include <zephyr/drivers/mipi_dbi.h>
#include <zephyr/drivers/spi.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(o431_st7789, CONFIG_DISPLAY_LOG_LEVEL);

namespace o431::st7789 {

namespace {

/* 面板：devicetree 的 chosen /zephyr,display（st7789v@0） */
const struct device *const kDisplay = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));

/* 背光：pwm-leds 里的 backlight 子节点（TIM10_CH1 / PB8） */
const struct led_dt_spec kBacklight = LED_DT_SPEC_GET(DT_NODELABEL(backlight));

/* 命令直通要用到 MIPI DBI 控制器：就是面板节点的父节点 */
const struct device *const kMipiDbi = DEVICE_DT_GET(DT_PARENT(DT_CHOSEN(zephyr_display)));

/* 8 位字长：ST7789 的命令/参数都是按字节发的 */
const struct mipi_dbi_config kDbiConfig =
	MIPI_DBI_CONFIG_DT(DT_CHOSEN(zephyr_display),
			   SPI_OP_MODE_CONTROLLER | SPI_WORD_SET(8), 0);

} /* namespace */

int Panel::init(uint8_t brightness)
{
	if (!device_is_ready(display_)) {
		LOG_ERR("display device %s is not ready", display_->name);
		return -ENODEV;
	}

	struct display_capabilities caps;
	int ret = capabilities(&caps);

	if (ret == 0) {
		LOG_INF("panel %s: %ux%u, pixel format 0x%02x", display_->name, caps.x_resolution,
			caps.y_resolution, static_cast<unsigned int>(caps.current_pixel_format));
	}

	/* 有些面板上电默认处于 blanking 状态，这里显式点亮 */
	ret = blanking(false);
	if (ret < 0) {
		LOG_WRN("blanking off failed (%d)", ret);
	}

	ret = setBrightness(brightness);
	if (ret < 0) {
		LOG_WRN("backlight init failed (%d)", ret);
	}

	return 0;
}

int Panel::capabilities(struct display_capabilities *caps) const
{
	if (!device_is_ready(display_)) {
		return -ENODEV;
	}

	display_get_capabilities(display_, caps);

	return 0;
}

int Panel::blanking(bool on)
{
	if (!device_is_ready(display_)) {
		return -ENODEV;
	}

	int ret = on ? display_blanking_on(display_) : display_blanking_off(display_);

	/* 驱动不支持 blanking 不算错误 */
	return (ret == -ENOSYS) ? 0 : ret;
}

int Panel::setBrightness(uint8_t percent)
{
	if (!led_is_ready_dt(&backlight_)) {
		LOG_ERR("backlight device %s is not ready", backlight_.dev->name);
		return -ENODEV;
	}

	if (percent > 100U) {
		percent = 100U;
	}

	return led_set_brightness_dt(&backlight_, percent);
}

int Panel::command(uint8_t cmd, const uint8_t *data, size_t len)
{
	if (!device_is_ready(kMipiDbi)) {
		LOG_ERR("mipi-dbi device %s is not ready", kMipiDbi->name);
		return -ENODEV;
	}

	return mipi_dbi_command_write(kMipiDbi, &kDbiConfig, cmd, data, len);
}

Panel &defaultPanel()
{
	static Panel panel(kDisplay, kBacklight);

	return panel;
}

} /* namespace o431::st7789 */
