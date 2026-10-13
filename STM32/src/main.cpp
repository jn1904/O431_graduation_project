/*
 * O431 —— 2.0 寸屏幕点亮测试（ST7789V2 240x320，SPI1）
 *
 * 目的是验证「STM32F407VET6 核心板 → POGO → 2.0 寸屏」这条硬件链路：
 *
 *   显示：Zephyr 的 sitronix,st7789v 驱动（MIPI DBI over SPI1）
 *   GUI ：LVGL v9。Zephyr 的 LVGL 集成会在 SYS_INIT 阶段按 devicetree
 *         的 chosen /zephyr,display 自动建好 display 对象，应用里直接
 *         建控件即可，不需要自己写 flush 回调。
 *
 * 屏上会显示：
 *   - 顶部蓝色标题栏
 *   - 8 段彩条（R G B Y C M W K），用于确认色序（RGB / BGR）与接线
 *   - 一条进度条 + 运行秒数（每 500ms 刷新一次）
 *   - 底部 LVGL 版本号
 *
 * 核心板 LED（PB2）同时以 1Hz 闪烁：如果屏是黑的但 LED 在闪，说明程序
 * 跑起来了，问题在屏侧（背光 / CS / DC / RST / SPI 接线）。
 *
 * 引脚定义见 boards/skystar_stm32f407vet6.overlay 与
 * doc/STM32F407引脚分配.md §2.4。
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/display.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/pwm.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

/*
 * LVGL 的公共头文件没有统一的 extern "C" 包装，从 C++ 里显式按 C 链接包含，
 * 避免符号被 C++ 名字改编。
 */
extern "C" {
#include <lvgl.h>
}

LOG_MODULE_REGISTER(o431_lcd, CONFIG_DISPLAY_LOG_LEVEL);

namespace {

constexpr int32_t kPanelWidth = 240;
constexpr int32_t kPanelHeight = 320;
constexpr uint8_t kBacklightPercent = 80;
constexpr uint32_t kUiPeriodMs = 500;
constexpr int32_t kColorBarTop = 58;

const struct device *const kDisplay = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));
const struct pwm_dt_spec kBacklight = PWM_DT_SPEC_GET(DT_NODELABEL(lcd_backlight));
const struct gpio_dt_spec kStatusLed = GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios);

lv_obj_t *g_uptime_label;
lv_obj_t *g_progress;

/* 背光：按百分比设置 PWM 占空比 */
int backlightSet(uint8_t percent)
{
	if (!pwm_is_ready_dt(&kBacklight)) {
		LOG_ERR("backlight PWM device %s is not ready", kBacklight.dev->name);
		return -ENODEV;
	}

	if (percent > 100U) {
		percent = 100U;
	}

	return pwm_set_pulse_dt(&kBacklight, kBacklight.period / 100U * percent);
}

/* 8 段彩条：肉眼确认像素格式 / 色序 / 每列像素是否正常 */
void createColorBars(lv_obj_t *parent)
{
	static const uint32_t kColors[] = {
		0xFF0000, /* R */
		0x00FF00, /* G */
		0x0000FF, /* B */
		0xFFFF00, /* Y */
		0x00FFFF, /* C */
		0xFF00FF, /* M */
		0xFFFFFF, /* W */
		0x000000, /* K */
	};
	constexpr int32_t kBarWidth = kPanelWidth / static_cast<int32_t>(ARRAY_SIZE(kColors));
	constexpr int32_t kBarHeight = 28;

	for (size_t i = 0; i < ARRAY_SIZE(kColors); ++i) {
		lv_obj_t *bar = lv_obj_create(parent);

		lv_obj_remove_style_all(bar);
		lv_obj_set_size(bar, kBarWidth, kBarHeight);
		lv_obj_set_pos(bar, static_cast<int32_t>(i) * kBarWidth, kColorBarTop);
		lv_obj_set_style_bg_color(bar, lv_color_hex(kColors[i]), LV_PART_MAIN);
		lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_MAIN);
	}
}

void buildUi()
{
	lv_obj_t *screen = lv_screen_active();

	lv_obj_set_style_bg_color(screen, lv_color_hex(0x101820), LV_PART_MAIN);

	/* 顶部标题栏 */
	lv_obj_t *header = lv_obj_create(screen);

	lv_obj_remove_style_all(header);
	lv_obj_set_size(header, kPanelWidth, 46);
	lv_obj_set_pos(header, 0, 0);
	lv_obj_set_style_bg_color(header, lv_color_hex(0x1F6FEB), LV_PART_MAIN);
	lv_obj_set_style_bg_opa(header, LV_OPA_COVER, LV_PART_MAIN);

	lv_obj_t *title = lv_label_create(header);

	lv_label_set_text(title, "O431  LCD  TEST");
	lv_obj_set_style_text_color(title, lv_color_white(), LV_PART_MAIN);
	lv_obj_set_style_text_font(title, &lv_font_montserrat_16, LV_PART_MAIN);
	lv_obj_align(title, LV_ALIGN_CENTER, 0, -7);

	lv_obj_t *subtitle = lv_label_create(header);

	lv_label_set_text_fmt(subtitle, "ST7789V2  %dx%d  SPI1", kPanelWidth, kPanelHeight);
	lv_obj_set_style_text_color(subtitle, lv_color_hex(0xCFE4FF), LV_PART_MAIN);
	lv_obj_align(subtitle, LV_ALIGN_CENTER, 0, 11);

	createColorBars(screen);

	/* 进度条 */
	g_progress = lv_bar_create(screen);
	lv_obj_set_size(g_progress, kPanelWidth - 40, 18);
	lv_obj_align(g_progress, LV_ALIGN_TOP_MID, 0, 104);
	lv_bar_set_range(g_progress, 0, 100);
	lv_bar_set_value(g_progress, 0, LV_ANIM_OFF);
	lv_obj_set_style_bg_color(g_progress, lv_color_hex(0x30363D), LV_PART_MAIN);
	lv_obj_set_style_bg_color(g_progress, lv_color_hex(0x3FB950), LV_PART_INDICATOR);

	/* 运行时间 */
	g_uptime_label = lv_label_create(screen);
	lv_label_set_text(g_uptime_label, "uptime  0 s");
	lv_obj_align(g_uptime_label, LV_ALIGN_TOP_MID, 0, 136);
	lv_obj_set_style_text_color(g_uptime_label, lv_color_hex(0xE6EDF3), LV_PART_MAIN);
	lv_obj_set_style_text_font(g_uptime_label, &lv_font_montserrat_16, LV_PART_MAIN);

	/* 底部版本号 */
	lv_obj_t *version = lv_label_create(screen);

	lv_label_set_text_fmt(version, "LVGL %d.%d.%d", LVGL_VERSION_MAJOR, LVGL_VERSION_MINOR,
			      LVGL_VERSION_PATCH);
	lv_obj_align(version, LV_ALIGN_BOTTOM_MID, 0, -6);
	lv_obj_set_style_text_color(version, lv_color_hex(0x8B949E), LV_PART_MAIN);
}

/* 每 500ms 刷新一次界面，同时给核心板 LED 做心跳 */
void uiTick(lv_timer_t *timer)
{
	static uint32_t ticks;

	ARG_UNUSED(timer);

	++ticks;

	lv_label_set_text_fmt(g_uptime_label, "uptime  %u s", ticks / 2U);
	lv_bar_set_value(g_progress, static_cast<int32_t>((ticks * 5U) % 101U), LV_ANIM_ON);

	if (gpio_is_ready_dt(&kStatusLed)) {
		(void)gpio_pin_toggle_dt(&kStatusLed);
	}
}

} /* namespace */

auto main() -> int
{
	int ret;

	LOG_INF("O431 LCD bring-up: ST7789V2 %dx%d on SPI1", kPanelWidth, kPanelHeight);

	if (!device_is_ready(kDisplay)) {
		LOG_ERR("display device %s is not ready", kDisplay->name);
		return -ENODEV;
	}

	struct display_capabilities caps;

	display_get_capabilities(kDisplay, &caps);
	LOG_INF("display %s: %ux%u, pixel format 0x%02x", kDisplay->name, caps.x_resolution,
		caps.y_resolution, static_cast<unsigned int>(caps.current_pixel_format));

	ret = backlightSet(kBacklightPercent);
	if (ret < 0) {
		LOG_WARN("backlight init failed (%d)", ret);
	}

	if (gpio_is_ready_dt(&kStatusLed)) {
		(void)gpio_pin_configure_dt(&kStatusLed, GPIO_OUTPUT_INACTIVE);
	}

	buildUi();
	lv_timer_create(uiTick, kUiPeriodMs, nullptr);

	/* 部分面板上电默认处于 blanking 状态，这里显式点亮 */
	ret = display_blanking_off(kDisplay);
	if (ret < 0 && ret != -ENOSYS) {
		LOG_WARN("display blanking off failed (%d)", ret);
	}

	while (true) {
		lv_timer_handler();
		k_msleep(10);
	}

	return 0;
}
