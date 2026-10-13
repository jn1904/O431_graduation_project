/*
 * AHT20 温湿度传感器驱动实现。协议说明见 aht20.h。
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <aht20.h>

#include <zephyr/devicetree.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(o431_aht20, CONFIG_LOG_DEFAULT_LEVEL);

namespace o431::aht20 {

namespace {

/* 测量结果 7 字节：状态 + 6 字节数据（最后一字节是 CRC） */
constexpr size_t kMeasureBytes = 7;
constexpr size_t kDataBytes = 6;
constexpr size_t kCommandBytes = 3;

/* 20 位原始值满量程 2^20 */
constexpr float kRawFullScale = 1048576.0f;

/* CRC-8：多项式 0x31，初值 0xFF（AHT20 数据手册） */
uint8_t crc8(const uint8_t *data, size_t len)
{
	uint8_t crc = 0xFFU;

	for (size_t i = 0; i < len; ++i) {
		crc ^= data[i];
		for (int bit = 0; bit < 8; ++bit) {
			crc = (crc & 0x80U) != 0U ? static_cast<uint8_t>((crc << 1) ^ 0x31U)
						  : static_cast<uint8_t>(crc << 1);
		}
	}

	return crc;
}

/* devicetree 上的节点：总线取父节点，地址取 reg */
const struct device *const kBus = DEVICE_DT_GET(DT_BUS(DT_NODELABEL(aht20)));

} /* namespace */

int Driver::init()
{
	if (!device_is_ready(i2c_)) {
		LOG_ERR("I2C bus %s is not ready", i2c_->name);
		return -ENODEV;
	}

	/* 上电后要等 >= 40ms 才接受命令，这里保守等 100ms */
	k_msleep(kPowerOnDelayMs);

	/* 0xBE 0x08 0x00：初始化，并让芯片做一次校准 */
	const uint8_t cmd[kCommandBytes] = {kCmdInitialize, 0x08, 0x00};
	int ret = i2c_write(i2c_, cmd, sizeof(cmd), address_);

	if (ret != 0) {
		LOG_ERR("no answer at 0x%02x on %s (%d)", address_, i2c_->name, ret);
		return ret;
	}

	k_msleep(kCalibrationDelayMs);

	uint8_t status = 0;

	ret = readStatus(&status);
	if (ret != 0) {
		return ret;
	}

	if ((status & kStatusCalibrated) == 0U) {
		/* 没校准也能出数，但精度存疑，提示一下 */
		LOG_WRN("AHT20 not calibrated (status 0x%02x)", status);
	} else {
		LOG_INF("AHT20 at 0x%02x on %s ready (status 0x%02x)", address_, i2c_->name,
			status);
	}

	return 0;
}

int Driver::readStatus(uint8_t *status) const
{
	const uint8_t cmd = kCmdReadStatus;
	int ret = i2c_write(i2c_, &cmd, 1, address_);

	if (ret != 0) {
		return ret;
	}

	return i2c_read(i2c_, status, 1, address_);
}

int Driver::trigger()
{
	const uint8_t cmd[kCommandBytes] = {kCmdMeasure, 0x33, 0x00};

	return i2c_write(i2c_, cmd, sizeof(cmd), address_);
}

int Driver::read(Sample *sample)
{
	uint8_t buf[kMeasureBytes];
	int ret = i2c_read(i2c_, buf, sizeof(buf), address_);

	if (ret != 0) {
		return ret;
	}

	if ((buf[0] & kStatusBusy) != 0U) {
		/* 还在转换 */
		return -EBUSY;
	}

	uint32_t raw_humidity = (static_cast<uint32_t>(buf[1]) << 12) |
				(static_cast<uint32_t>(buf[2]) << 4) |
				(static_cast<uint32_t>(buf[3]) >> 4);
	uint32_t raw_temperature = ((static_cast<uint32_t>(buf[3]) & 0x0FU) << 16) |
				   (static_cast<uint32_t>(buf[4]) << 8) |
				   static_cast<uint32_t>(buf[5]);

	sample->humidity_percent = static_cast<float>(raw_humidity) * 100.0f / kRawFullScale;
	sample->temperature_c = static_cast<float>(raw_temperature) * 200.0f / kRawFullScale - 50.0f;
	sample->crc_ok = (crc8(&buf[1], kDataBytes) == buf[kDataBytes]);

	return 0;
}

int Driver::measure(Sample *sample)
{
	int ret = trigger();

	if (ret != 0) {
		return ret;
	}

	/* 转换 75~80ms，这里等满 80ms */
	k_msleep(kConversionMs);

	return read(sample);
}

Driver &defaultSensor()
{
	static Driver sensor(kBus, DT_REG_ADDR(DT_NODELABEL(aht20)));

	return sensor;
}

} /* namespace o431::aht20 */
