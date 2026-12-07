// FocalTech FT6336 电容触摸驱动（FT6x36 系列最小实现，软件 I2C 0x38）
// SPDX-License-Identifier: Apache-2.0

#ifndef O431_FT6336_H_
#define O431_FT6336_H_

#include <stddef.h>
#include <stdint.h>

#include <zephyr/device.h>

#if defined(CONFIG_LVGL)
// LVGL 公共头无统一 extern "C" 包装，从 C++ 显式按 C 链接包含
extern "C" {
#include <lvgl.h>
}
#endif

namespace o431::ft6336 {

// 7 位 I2C 地址
constexpr uint8_t kDefaultAddress = 0x38;

// 寄存器
enum Reg : uint8_t {
	kRegDeviceMode = 0x00,
	kRegTdStatus = 0x02,
	kRegP1XHigh = 0x03,
	kRegP1XLow = 0x04,
	kRegP1YHigh = 0x05,
	kRegP1YLow = 0x06,
	// P1_XH..P1_YL 连续 6 字节，可一次 burst 读完
	kPointBytes = 6,
};

constexpr uint8_t kTouchPointsMask = 0x0F;  // TD_STATUS[3:0]
constexpr uint8_t kPositionHighMask = 0x0F; // P1_xH[3:0]
constexpr uint8_t kTouchIdMask = 0xF0;      // P1_YH[7:4]

// 一次采样结果
struct Point {
	uint16_t x;
	uint16_t y;
	bool pressed;
};

// 坐标轴映射：先 swap_xy，再按 width/height 镜像，三个开关都作用在屏幕坐标系
struct Mapping {
	// 默认对应「横屏 320x240」（屏转 90° + 画面 mdac=0xA0 转 180°）
	bool swap_xy = true;
	bool invert_x = true;
	bool invert_y = true;
	uint16_t width = 320;
	uint16_t height = 240;
};

// 绑定一条 I2C 总线 + 地址的最小驱动
class Touch {
public:
	Touch(const struct device *i2c, uint8_t address = kDefaultAddress,
	      const Mapping &mapping = Mapping())
		: i2c_(i2c), address_(address), mapping_(mapping)
	{
	}

	// 检查总线就绪并读一次 TD_STATUS 确认芯片应答
	int init();

	// 读一次触摸状态（0=成功，是否有触摸看 point->pressed；负值为 I2C 错误码）
	int read(Point *point);

	const struct device *i2c() const
	{
		return i2c_;
	}
	uint8_t address() const
	{
		return address_;
	}
	const Mapping &mapping() const
	{
		return mapping_;
	}
	Mapping &mapping()
	{
		return mapping_;
	}

#if defined(CONFIG_LVGL)
	// 建 LVGL 指针输入设备，回调里直接调 read()
	lv_indev_t *createLvglIndev();
#endif

private:
	int readRaw(uint16_t *raw_x, uint16_t *raw_y, bool *pressed) const;

#if defined(CONFIG_LVGL)
	static void lvglReadCallback(lv_indev_t *indev, lv_indev_data_t *data);
#endif

	const struct device *i2c_;
	uint8_t address_;
	Mapping mapping_;
};

// 用 devicetree 上的节点（DT_NODELABEL(ft6336)）建一个实例
Touch &defaultTouch();

} // namespace o431::ft6336

#endif // O431_FT6336_H_
