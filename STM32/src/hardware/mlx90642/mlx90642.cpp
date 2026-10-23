/*
 * Melexis MLX90642 驱动实现。协议与换算见 mlx90642.h 的文件头注释。
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <mlx90642.h>

#include <zephyr/devicetree.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/clock.h>
#include <zephyr/sys/util.h>

LOG_MODULE_REGISTER(o431_mlx90642, CONFIG_LOG_DEFAULT_LEVEL);

namespace o431::mlx90642 {

namespace {

/* devicetree 上的节点：总线取父节点，地址取 reg（默认 0x66） */
const struct device *const kBus = DEVICE_DT_GET(DT_BUS(DT_NODELABEL(mlx90642)));

/* 两个字节拼一个 16 位值，高字节在前 */
uint16_t be16(const uint8_t *p)
{
	return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

uint8_t refreshRateToHz(RefreshRate rate)
{
	switch (rate) {
	case RefreshRate::k2Hz:
		return 2;
	case RefreshRate::k4Hz:
		return 4;
	case RefreshRate::k8Hz:
		return 8;
	case RefreshRate::k16Hz:
		return 16;
	}

	return 0;
}

} /* namespace */

/* ------------------------------------------------------------------ */
/* 底层访问                                                            */
/* ------------------------------------------------------------------ */

int Driver::readBlock(uint16_t address, void *buf, size_t bytes) const
{
	/* 内存按 16 位字寻址：先写 2 字节地址，再重复起始 + 块读 */
	const uint8_t addr[2] = {static_cast<uint8_t>(address >> 8),
				 static_cast<uint8_t>(address & 0xFF)};

	return i2c_write_read(i2c_, address_, addr, sizeof(addr), buf, bytes);
}

int Driver::writeReg16(uint16_t address, uint16_t value) const
{
	const uint8_t buf[4] = {static_cast<uint8_t>(address >> 8),
				static_cast<uint8_t>(address & 0xFF),
				static_cast<uint8_t>(value >> 8),
				static_cast<uint8_t>(value & 0xFF)};

	return i2c_write(i2c_, buf, sizeof(buf), address_);
}

int Driver::readReg16(uint16_t address, uint16_t *value) const
{
	uint8_t buf[2];
	int ret = readBlock(address, buf, sizeof(buf));

	if (ret != 0) {
		return ret;
	}

	*value = be16(buf);

	return 0;
}

int Driver::writeConfig(uint16_t config_address, uint16_t value) const
{
	/* [0x3A 0x2E][配置地址][值] */
	const uint8_t buf[6] = {static_cast<uint8_t>(kOpcodeConfig >> 8),
				static_cast<uint8_t>(kOpcodeConfig & 0xFF),
				static_cast<uint8_t>(config_address >> 8),
				static_cast<uint8_t>(config_address & 0xFF),
				static_cast<uint8_t>(value >> 8),
				static_cast<uint8_t>(value & 0xFF)};

	return i2c_write(i2c_, buf, sizeof(buf), address_);
}

/* ------------------------------------------------------------------ */
/* 帧统计                                                              */
/* ------------------------------------------------------------------ */

void Frame::copyHundredths(int16_t *out) const
{
	for (size_t i = 0; i < kPixelCount; ++i) {
		out[i] = hundredths(rawValue(i));
	}
}

Frame::Stats Frame::stats() const
{
	Stats s{0.0f, 0.0f, 0.0f, 0};

	float sum = 0.0f;
	float min_c = 1000.0f;
	float max_c = -1000.0f;

	for (size_t i = 0; i < kPixelCount; ++i) {
		if (!valid(i)) {
			continue;
		}

		const float t = temperature(i);

		/* 再挡一层离谱值：传感器量程 -40..260 °C */
		if (t < -100.0f || t > 300.0f) {
			continue;
		}

		sum += t;
		if (t < min_c) {
			min_c = t;
		}
		if (t > max_c) {
			max_c = t;
		}
		++s.valid_pixels;
	}

	if (s.valid_pixels > 0U) {
		s.min_c = min_c;
		s.max_c = max_c;
		s.avg_c = sum / static_cast<float>(s.valid_pixels);
	}

	return s;
}

/* ------------------------------------------------------------------ */
/* 初始化                                                              */
/* ------------------------------------------------------------------ */

void Driver::calibrateReadyBit()
{
	uint8_t probe[2];

	for (int attempt = 0; attempt < 8; ++attempt) {
		uint16_t before = 0;
		uint16_t after = 0;

		if (readFlags(&before) != 0) {
			break;
		}

		/* 从数组首地址读一个字会清掉 READY（数据手册 §4.3） */
		if (readBlock(kRamObjectTemp, probe, sizeof(probe)) != 0) {
			break;
		}

		if (readFlags(&after) != 0) {
			break;
		}

		const uint16_t cleared = static_cast<uint16_t>(before & ~after);

		/* 只清掉一位才算标定成功 */
		if (cleared != 0U && (cleared & (cleared - 1U)) == 0U) {
			for (uint8_t bit = 0; bit < 16; ++bit) {
				if ((cleared & BIT(bit)) != 0U) {
					ready_bit_ = bit;
					break;
				}
			}

			LOG_INF("READY flag = bit %u of 0x3C14 (0x%04x -> 0x%04x)", ready_bit_,
				before, after);
			return;
		}

		/* 可能刚好在转换中（READY 还没置起），等下一帧再试 */
		k_msleep(60);
	}

	LOG_WRN("READY flag bit not identified, falling back to progress bar");
}

int Driver::init()
{
	if (!device_is_ready(i2c_)) {
		LOG_ERR("I2C bus %s is not ready", i2c_->name);
		return -ENODEV;
	}

	ready_bit_ = kUnknownBit;

	FwVersion fw{};
	int ret = readFwVersion(&fw);

	/* 默认地址不通就试另一个（EEPROM SA 被写成 0x00 时器件走 0x33） */
	if (ret != 0 && address_ == kDefaultAddress) {
		address_ = kAlternateAddress;
		ret = readFwVersion(&fw);

		if (ret == 0) {
			LOG_INF("no answer at 0x%02x, device uses 0x%02x instead",
				kDefaultAddress, kAlternateAddress);
		}
	}

	if (ret != 0) {
		LOG_ERR("no MLX90642 answer at 0x%02x on %s (%d)", address_, i2c_->name, ret);
		return ret;
	}

	LOG_INF("MLX90642 at 0x%02x on %s, FW %u.%u.%u", address_, i2c_->name, fw.major,
		fw.minor, fw.patch);

	RefreshRate rate{};

	if (readRefreshRate(&rate) == 0) {
		LOG_INF("refresh rate %u Hz", refreshRateToHz(rate));
	}

	calibrateReadyBit();

	return 0;
}

int Driver::readFwVersion(FwVersion *version) const
{
	uint16_t high = 0;
	uint16_t low = 0;
	int ret = readReg16(kFlashFwVersion, &high);

	if (ret != 0) {
		return ret;
	}

	ret = readReg16(static_cast<uint16_t>(kFlashFwVersion + 2), &low);
	if (ret != 0) {
		return ret;
	}

	version->major = static_cast<uint8_t>(high >> 8);
	version->minor = static_cast<uint8_t>(low & 0xFF);
	version->patch = static_cast<uint8_t>(low >> 8);

	return 0;
}

int Driver::readRefreshRate(RefreshRate *rate) const
{
	uint16_t raw = 0;
	int ret = readReg16(kEepromRefreshRate, &raw);

	if (ret != 0) {
		return ret;
	}

	*rate = static_cast<RefreshRate>(raw & 0x07U);

	return 0;
}

int Driver::setRefreshRate(RefreshRate rate) const
{
	return writeConfig(kEepromRefreshRate, static_cast<uint16_t>(rate));
}

/* ------------------------------------------------------------------ */
/* 状态                                                                */
/* ------------------------------------------------------------------ */

int Driver::readFlags(uint16_t *flags) const
{
	return readReg16(kRamFlags, flags);
}

int Driver::readProgress(uint8_t *percent) const
{
	uint16_t raw = 0;
	int ret = readReg16(kRamProgress, &raw);

	if (ret != 0) {
		return ret;
	}

	*percent = (raw > 100U) ? 100U : static_cast<uint8_t>(raw);

	return 0;
}

int Driver::waitForFrame(k_timeout_t timeout) const
{
	const k_timepoint_t end = sys_timepoint_calc(timeout);

	while (!sys_timepoint_expired(end)) {
		if (ready_bit_ != kUnknownBit) {
			uint16_t flags = 0;

			if (readFlags(&flags) == 0 && (flags & BIT(ready_bit_)) != 0U) {
				return 0;
			}
		} else {
			uint8_t progress = 0;

			if (readProgress(&progress) == 0 && progress >= 100U) {
				return 0;
			}
		}

		k_msleep(5);
	}

	return -EAGAIN;
}

/* ------------------------------------------------------------------ */
/* 数据                                                                */
/* ------------------------------------------------------------------ */

int Driver::readSensorTemp(float *celsius) const
{
	uint16_t raw = 0;
	int ret = readReg16(kRamSensorTemp, &raw);

	if (ret != 0) {
		return ret;
	}

	*celsius = static_cast<float>(static_cast<int16_t>(raw)) * kSensorTempPerLsb;

	return 0;
}

int Driver::readPixelTemp(uint8_t row, uint8_t col, float *celsius) const
{
	if (row >= kHeight || col >= kWidth) {
		return -EINVAL;
	}

	const size_t index = static_cast<size_t>(row) * kWidth + col;
	uint16_t raw = 0;
	int ret = readReg16(static_cast<uint16_t>(kRamObjectTemp + index * 2), &raw);

	if (ret != 0) {
		return ret;
	}

	const int16_t value = static_cast<int16_t>(raw);

	if (value == kInvalidRaw) {
		return -EAGAIN;
	}

	*celsius = static_cast<float>(value) * kObjectTempPerLsb;

	return 0;
}

int Driver::readFrame(Frame *frame) const
{
	/* 从数组首地址整块读：768 字 = 1536 字节，同时清 READY */
	return readBlock(kRamObjectTemp, frame->raw, sizeof(frame->raw));
}

int Driver::readRawFrame(uint16_t *raw) const
{
	uint8_t buf[kPixelCount * 2];
	int ret = readBlock(kRamRawIr, buf, sizeof(buf));

	if (ret != 0) {
		return ret;
	}

	for (size_t i = 0; i < kPixelCount; ++i) {
		raw[i] = be16(&buf[i * 2]);
	}

	return 0;
}

/* ------------------------------------------------------------------ */
/* 控制                                                                */
/* ------------------------------------------------------------------ */

int Driver::forceStart() const
{
	return writeReg16(kRegCommand, kCmdForceStart);
}

int Driver::sleep() const
{
	return writeReg16(kRegCommand, kCmdSleep);
}

int Driver::wake() const
{
	const uint8_t opcode = kOpcodeWakeUp;

	return i2c_write(i2c_, &opcode, 1, address_);
}

int Driver::reset() const
{
	return writeReg16(kRegCommand, kCmdReset);
}

int Driver::setEmissivity(uint16_t raw) const
{
	return writeConfig(kEepromEmissivity, raw);
}

int Driver::setBackgroundTemperature(float celsius) const
{
	/* 单位 0.01 °C 的二补码；0x8000 表示取消该补偿 */
	const int32_t scaled = static_cast<int32_t>(celsius * 100.0f);

	if (scaled < -32768 || scaled > 32767) {
		return -EINVAL;
	}

	return writeConfig(kEepromBackgroundTemp, static_cast<uint16_t>(scaled));
}

Driver &defaultSensor()
{
	static Driver sensor(kBus, DT_REG_ADDR(DT_NODELABEL(mlx90642)));

	return sensor;
}

} /* namespace o431::mlx90642 */
