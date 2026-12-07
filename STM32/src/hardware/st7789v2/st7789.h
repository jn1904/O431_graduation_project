// Sitronix ST7789V/V2 面板驱动（2.0 寸 240x320；寄存器级初始化在 devicetree + Zephyr 驱动里）
// SPDX-License-Identifier: Apache-2.0

#ifndef O431_ST7789_H_
#define O431_ST7789_H_

#include <stddef.h>
#include <stdint.h>

#include <zephyr/device.h>
#include <zephyr/drivers/display.h>
#include <zephyr/drivers/led.h>

namespace o431::st7789 {

// 2.0 寸面板的物理分辨率
constexpr uint16_t kWidth = 240;
constexpr uint16_t kHeight = 320;

// 默认背光亮度（0~100）：实测 80% 偏暗，调到 95%
constexpr uint8_t kDefaultBrightness = 95;

// 本驱动会用到的 ST7789 命令
enum Command : uint8_t {
	kCmdSleepIn = 0x10,
	kCmdSleepOut = 0x11,
	kCmdInversionOff = 0x20,
	kCmdInversionOn = 0x21,
	kCmdDisplayOff = 0x28,
	kCmdDisplayOn = 0x29,
	kCmdColumnAddressSet = 0x2A,
	kCmdRowAddressSet = 0x2B,
	kCmdMemoryWrite = 0x2C,
	kCmdMemoryAccessCtrl = 0x36,
	kCmdPixelFormat = 0x3A,
};

// MADCTL 位定义，改屏幕方向 / 色序时用得上
constexpr uint8_t kMadctlMy = 0x80;  // 行地址方向
constexpr uint8_t kMadctlMx = 0x40;  // 列地址方向
constexpr uint8_t kMadctlMv = 0x20;  // 行列交换
constexpr uint8_t kMadctlMl = 0x10;  // 垂直刷新方向
constexpr uint8_t kMadctlBgr = 0x08; // RGB/BGR 顺序：红蓝反了就加它

class Panel {
public:
	Panel(const struct device *display, const struct led_dt_spec &backlight)
		: display_(display), backlight_(backlight)
	{
	}

	// 就绪检查 + 上报分辨率/像素格式 + 点亮面板 + 打开背光
	int init(uint8_t brightness = kDefaultBrightness);

	// 显示能力（分辨率、像素格式），失败返回负错误码
	int capabilities(struct display_capabilities *caps) const;

	// blanking：true = 熄屏，false = 点亮
	int blanking(bool on);

	// 背光亮度 0~100
	int setBrightness(uint8_t percent);

	// 直接给面板发一条命令（只写，data 可为空）
	int command(uint8_t cmd, const uint8_t *data = nullptr, size_t len = 0);

	// 打开/关闭面板反色
	int setInversion(bool on)
	{
		return command(on ? kCmdInversionOn : kCmdInversionOff);
	}

	const struct device *device() const
	{
		return display_;
	}

private:
	const struct device *display_;
	struct led_dt_spec backlight_;
};

// 用 devicetree 上的节点（zephyr,display 与 backlight）建一个实例
Panel &defaultPanel();

} // namespace o431::st7789

#endif // O431_ST7789_H_
