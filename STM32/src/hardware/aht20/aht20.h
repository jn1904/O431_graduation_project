/*
 * AHT20 温湿度传感器驱动（Aosong / ASAIR）。
 *
 * 硬件连接（见 boards/skystar_stm32f407vet6.overlay）：
 *   总线 : 硬件 I2C1（PB6 = SCL，PB7 = SDA，100 kHz）
 *   地址 : 0x38
 *   引脚文档里 I2C1 是留给 MLX90642 热阵列（0x33）的，两者地址不冲突。
 *
 * 协议（AHT20 数据手册 §5.4~5.6）：
 *   上电          等待 >= 40ms 才能收命令
 *   0xBE 0x08 0x00  初始化 + 校准，随后等待 10ms
 *   0xAC 0x33 0x00  触发一次测量，转换需要 75~80ms
 *   （随后直接读 7 字节）
 *   0x71            读状态字：bit7 = 忙，bit3 = 已校准
 *
 *   7 字节数据：[状态][RH19:12][RH11:4][RH3:0|T19:16][T15:8][T7:0][CRC]
 *     RH  = 20 位原始值 * 100 / 2^20      (%)
 *     T   = 20 位原始值 * 200 / 2^20 - 50 (℃)
 *     CRC = 对前 6 个数据字节做 CRC-8，多项式 0x31，初值 0xFF
 *
 * 注意：转换要 80ms。如果不想在 LVGL 回调里 sleep，可以用
 * trigger() →（等一会儿）→ read() 两段式，read() 会检查忙标志并返回 -EBUSY。
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef O431_AHT20_H_
#define O431_AHT20_H_

#include <stddef.h>
#include <stdint.h>

#include <zephyr/device.h>

namespace o431::aht20 {

/* 7 位 I2C 地址 */
constexpr uint8_t kDefaultAddress = 0x38;

/* 命令 */
enum Command : uint8_t {
	kCmdInitialize = 0xBE, /* + 0x08 0x00 */
	kCmdMeasure = 0xAC,    /* + 0x33 0x00 */
	kCmdSoftReset = 0xBA,
	kCmdReadStatus = 0x71,
};

/* 状态字位 */
constexpr uint8_t kStatusBusy = 0x80;
constexpr uint8_t kStatusCalibrated = 0x08;

/* 时序（ms） */
constexpr uint32_t kPowerOnDelayMs = 100;
constexpr uint32_t kCalibrationDelayMs = 10;
constexpr uint32_t kConversionMs = 80;

/* 测量结果 */
struct Sample {
	float temperature_c;
	float humidity_percent;
	/* 数据手册的 CRC-8 校验结果；不关心可以忽略 */
	bool crc_ok;
};

/*
 * 最小 AHT20 驱动，绑定一条 I2C 总线 + 一个地址。
 *
 * 典型用法：
 *     o431::aht20::Driver sensor(i2c_dev);
 *     o431::aht20::Sample sample;
 *     if (sensor.init() == 0 && sensor.measure(&sample) == 0) { ... }
 */
class Driver {
public:
	Driver(const struct device *i2c, uint8_t address = kDefaultAddress)
		: i2c_(i2c), address_(address)
	{
	}

	/* 上电等待 + 0xBE 初始化 + 校准检查 */
	int init();

	/* 触发一次测量（非阻塞），返回 0 表示命令已发出 */
	int trigger();

	/*
	 * 读取上一次触发的测量结果。
	 * 芯片还在转换时返回 -EBUSY。
	 */
	int read(Sample *sample);

	/* 触发 + 等 80ms + 读取（阻塞版，方便不介意等的地方用） */
	int measure(Sample *sample);

	/* 读状态字 */
	int readStatus(uint8_t *status) const;

	const struct device *i2c() const
	{
		return i2c_;
	}
	uint8_t address() const
	{
		return address_;
	}

private:
	const struct device *i2c_;
	uint8_t address_;
};

/* 用 devicetree 上的节点（DT_NODELABEL(aht20)）建一个实例 */
Driver &defaultSensor();

} /* namespace o431::aht20 */

#endif /* O431_AHT20_H_ */
