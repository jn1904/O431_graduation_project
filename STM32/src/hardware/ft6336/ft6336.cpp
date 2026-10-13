/*
 * FocalTech FT6336 触摸驱动实现。
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <ft6336.h>

#include <zephyr/devicetree.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(o431_ft6336, CONFIG_LOG_DEFAULT_LEVEL);

namespace o431::ft6336 {

namespace {

/* devicetree 上的触摸节点：总线取父节点，地址取 reg */
const struct device *const kBus = DEVICE_DT_GET(DT_BUS(DT_NODELABEL(ft6336)));

} /* namespace */

int Touch::init()
{
	if (!device_is_ready(i2c_)) {
		LOG_ERR("I2C bus %s is not ready", i2c_->name);
		return -ENODEV;
	}

	/* 探一下：能读到 TD_STATUS 就说明芯片在总线上应答了 */
	uint8_t status = 0;
	int ret = i2c_reg_read_byte(i2c_, address_, kRegTdStatus, &status);

	if (ret != 0) {
		LOG_ERR("no answer at 0x%02x on %s (%d)", address_, i2c_->name, ret);
		return ret;
	}

	LOG_INF("FT6336 at 0x%02x on %s (TD_STATUS=0x%02x)", address_, i2c_->name, status);

	return 0;
}

int Touch::readRaw(uint16_t *raw_x, uint16_t *raw_y, bool *pressed) const
{
	uint8_t status = 0;
	int ret = i2c_reg_read_byte(i2c_, address_, kRegTdStatus, &status);

	if (ret != 0) {
		return ret;
	}

	if ((status & kTouchPointsMask) == 0U) {
		/* 没有触摸点，坐标保持上一次的值，只上报「松开」 */
		*pressed = false;
		return 0;
	}

	uint8_t buf[kPointBytes];

	ret = i2c_burst_read(i2c_, address_, kRegP1XHigh, buf, sizeof(buf));
	if (ret != 0) {
		return ret;
	}

	*raw_x = static_cast<uint16_t>(((buf[0] & kPositionHighMask) << 8) | buf[1]);
	*raw_y = static_cast<uint16_t>(((buf[2] & kPositionHighMask) << 8) | buf[3]);
	*pressed = true;

	return 0;
}

int Touch::read(Point *point)
{
	uint16_t raw_x = 0;
	uint16_t raw_y = 0;
	bool pressed = false;

	int ret = readRaw(&raw_x, &raw_y, &pressed);
	if (ret != 0) {
		return ret;
	}

	if (!pressed) {
		point->pressed = false;
		return 0;
	}

	uint16_t x = raw_x;
	uint16_t y = raw_y;

	if (mapping_.swap_xy) {
		uint16_t tmp = x;

		x = y;
		y = tmp;
	}

	if (mapping_.invert_x && mapping_.width > 0U) {
		x = static_cast<uint16_t>(mapping_.width - 1U - x);
	}
	if (mapping_.invert_y && mapping_.height > 0U) {
		y = static_cast<uint16_t>(mapping_.height - 1U - y);
	}

	/* 控制器偶尔会给出越界值，夹到屏幕范围内 */
	if (mapping_.width > 0U && x >= mapping_.width) {
		x = mapping_.width - 1U;
	}
	if (mapping_.height > 0U && y >= mapping_.height) {
		y = mapping_.height - 1U;
	}

	point->x = x;
	point->y = y;
	point->pressed = true;

	return 0;
}

#if defined(CONFIG_LVGL)

lv_indev_t *Touch::createLvglIndev()
{
	lv_indev_t *indev = lv_indev_create();

	if (indev == nullptr) {
		LOG_ERR("cannot create LVGL indev");
		return nullptr;
	}

	lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
	lv_indev_set_read_cb(indev, lvglReadCallback);
	lv_indev_set_user_data(indev, this);

	return indev;
}

void Touch::lvglReadCallback(lv_indev_t *indev, lv_indev_data_t *data)
{
	auto *self = static_cast<Touch *>(lv_indev_get_user_data(indev));
	Point point{};

	/*
	 * 读失败或没有触摸点都当「松开」。松开时不写坐标，LVGL 的 data 是
	 * 复用的，这样能保留最后一个按下点，抬起事件仍然落在正确的位置上。
	 */
	if (self == nullptr || self->read(&point) != 0 || !point.pressed) {
		data->state = LV_INDEV_STATE_RELEASED;
		return;
	}

	data->point.x = static_cast<int32_t>(point.x);
	data->point.y = static_cast<int32_t>(point.y);
	data->state = LV_INDEV_STATE_PRESSED;
}

#endif /* CONFIG_LVGL */

Touch &defaultTouch()
{
	static Touch touch(kBus, DT_REG_ADDR(DT_NODELABEL(ft6336)));

	return touch;
}

} /* namespace o431::ft6336 */
