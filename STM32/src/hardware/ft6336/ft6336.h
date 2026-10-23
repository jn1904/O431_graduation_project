/*
 * FocalTech FT6336 电容触摸驱动（FT6x36 系列，最小实现）。
 *
 * 硬件连接（见 boards/skystar_stm32f407vet6.overlay 与
 * doc/STM32F407引脚分配.md §2.4）：
 *   SDA / SCL : 软件 I2C（PD10 / PE13），与 AP3216C 共用
 *   地址      : 0x38
 *   TP_INT    : PE2（本驱动用轮询读取，该脚目前只做预留）
 *   复位      : 与 LCD_RST(PE1) 共用，由屏幕侧负责
 *
 * 只用到三个寄存器：
 *   0x02 TD_STATUS  低 4 位 = 当前触摸点数
 *   0x03 P1_XH      [7:6]=事件标志 [3:0]=X[11:8]
 *   0x04 P1_XL      X[7:0]
 *   0x05 P1_YH      [7:4]=触摸 ID  [3:0]=Y[11:8]
 *   0x06 P1_YL      Y[7:0]
 *
 * 坐标轴映射放在这里的 Mapping 里（不是 devicetree），因为这块屏最容易
 * 出问题的地方就是「寄存器 X/Y 和屏幕方向对不上」：
 *   - 本屏控制器原生就是竖屏，寄存器 X = 水平 0..239、寄存器 Y = 垂直 0..319，
 *     所以默认 three 个开关全关；
 *   - 换成别的屏/别的贴装方向时，按现象打开 swap_xy / invert_x / invert_y
 *     即可，不用动其它代码。
 */

#ifndef O431_FT6336_H_
#define O431_FT6336_H_

#include <stddef.h>
#include <stdint.h>

#include <zephyr/device.h>

#if defined(CONFIG_LVGL)
/* LVGL 的公共头文件没有统一的 extern "C" 包装，从 C++ 里显式按 C 链接包含 */
extern "C" {
#include <lvgl.h>
}
#endif

namespace o431::ft6336 {

/* 7 位 I2C 地址 */
constexpr uint8_t kDefaultAddress = 0x38;

/* 寄存器 */
enum Reg : uint8_t {
	kRegDeviceMode = 0x00,
	kRegTdStatus = 0x02,
	kRegP1XHigh = 0x03,
	kRegP1XLow = 0x04,
	kRegP1YHigh = 0x05,
	kRegP1YLow = 0x06,
	/* P1_XH..P1_YL 连续 6 字节，可以一次 burst 读完 */
	kPointBytes = 6,
};

constexpr uint8_t kTouchPointsMask = 0x0F;  /* TD_STATUS[3:0] */
constexpr uint8_t kPositionHighMask = 0x0F; /* P1_xH[3:0] */
constexpr uint8_t kTouchIdMask = 0xF0;      /* P1_YH[7:4] */

/* 一次采样的结果 */
struct Point {
	uint16_t x;
	uint16_t y;
	bool pressed;
};

/*
 * 坐标轴映射。先做 swap_xy，再按 width/height 做镜像，
 * 也就是三个开关都作用在「屏幕坐标系」上，所见即所得。
 */
struct Mapping {
	/*
	 * 默认值对应「横屏 320x240」：屏转 90° 后触摸的原始 X/Y 需要互换，
	 * 屏幕坐标系是 320 宽 x 240 高。
	 * 如果触摸点和手指位置左右/上下差一段，按现象打开 invert_x / invert_y。
	 */
	bool swap_xy = true;
	bool invert_x = true;  /* 画面 mdac=0xA0（相对 0x60 转 180°），两轴都要翻 */
	bool invert_y = true;
	uint16_t width = 320;
	uint16_t height = 240;
};

/*
 * 最小 FT6336 驱动，绑定一条 I2C 总线 + 一个地址。
 *
 * 典型用法：
 *     o431::ft6336::Touch touch(i2c_dev, o431::ft6336::kDefaultAddress);
 *     if (touch.init() == 0) { lv_indev_t *indev = touch.createLvglIndev(); }
 */
class Touch {
public:
	Touch(const struct device *i2c, uint8_t address = kDefaultAddress,
	      const Mapping &mapping = Mapping())
		: i2c_(i2c), address_(address), mapping_(mapping)
	{
	}

	/* 检查总线是否就绪，并读一次 TD_STATUS 确认芯片应答 */
	int init();

	/*
	 * 读一次触摸状态。
	 * 返回 0 表示读取成功（是否有触摸看 point->pressed），
	 * 负值是 I2C 错误码。
	 */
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
	/* 建一个 LVGL 指针输入设备，回调里直接调 read() */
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

/* 用 devicetree 上的节点（DT_NODELABEL(ft6336)）建一个实例 */
Touch &defaultTouch();

} /* namespace o431::ft6336 */

#endif /* O431_FT6336_H_ */
