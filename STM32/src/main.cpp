/*
 * O431 —— 本地设备主控板外设点亮测试
 *        ST7789V2 (240x320) + FT6336 触摸 + AP3216C 环境光 + AHT20 温湿度
 *
 * 目的是验证「STM32F407VET6 核心板 → POGO/排针 → 各外设模块」的硬件链路。
 *
 *   屏幕：src/hardware/st7789v2（面板驱动模块：就绪检查、blanking、背光、
 *         ST7789 命令直通；寄存器级初始化在 devicetree 的 st7789v@0 节点里，
 *         由 Zephyr 的 st7789v + mipi-dbi 驱动执行）
 *   触摸：src/hardware/ft6336（FT6336 驱动模块：直接读写寄存器、坐标轴映射，
 *         并创建 LVGL 指针输入设备）
 *   光感：src/hardware/ap3216（AP3216C，软件 I2C，与触摸共用）
 *   温湿度：src/hardware/aht20（AHT20，硬件 I2C1）
 *   GUI ：LVGL v9。显示部分由 Zephyr 的 LVGL 集成按 chosen /zephyr,display
 *         自动建好 display 对象，本文件只负责建控件。
 *
 * 屏上会显示：
 *   - 顶部蓝色标题栏
 *   - 8 段彩条（R G B Y C M W K），用于确认色序（RGB / BGR）与接线
 *   - AP3216C：ALS 原始值（大字）+ 亮度条 + PS / IR
 *   - AHT20  ：温度（左）+ 湿度（右）
 *   - 「TAP ME」按钮：点一下计数 +1，按钮底色跟着变，验证触摸事件链
 *   - 底部一行：触摸坐标（右）+ 点击次数（左）、LVGL 版本 + 运行秒数
 *   - 手指按住时有一个红色十字圈跟手
 *
 * 核心板 LED（PB2）以 1Hz 闪烁：如果屏是黑的但 LED 在闪，说明程序跑起来
 * 了，问题在屏侧（背光 / CS / DC / RST / SPI 接线）。
 *
 * 引脚定义见 boards/skystar_stm32f407vet6.overlay 与
 * doc/STM32F407引脚分配.md。
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <aht20.h>
#include <ap3216.h>
#include <ft6336.h>
#include <st7789.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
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

/* ---- 屏幕布局（240x320 竖屏，尺寸来自 st7789 驱动模块）---- */
constexpr int32_t kPanelWidth = o431::st7789::kWidth;
constexpr int32_t kPanelHeight = o431::st7789::kHeight;
constexpr int32_t kHeaderHeight = 44;
constexpr int32_t kColorBarTop = 48;
constexpr int32_t kColorBarHeight = 20;
constexpr int32_t kLightTitleY = 74;
constexpr int32_t kAlsValueY = 92;
constexpr int32_t kAlsBarY = 116;
constexpr int32_t kPsIrY = 136;
constexpr int32_t kClimateTitleY = 158;
constexpr int32_t kClimateValueY = 176;
constexpr int32_t kButtonY = 206;
constexpr int32_t kStatusLineY = 250;
constexpr int32_t kCrosshairSize = 28;

/* ---- 时间参数 ---- */
constexpr uint32_t kStatusPeriodMs = 500;  /* 秒表 / 光感刷新周期 */
constexpr uint32_t kClimatePeriodMs = 250; /* AHT20：触发/读取交替 → 2Hz */
constexpr uint32_t kTouchPeriodMs = 40;    /* 触摸采样周期 */

/*
 * ALS 是 16 位原始计数值（不是 lux，换算 lux 需要按数据手册标定）。
 * 室内常见几百到几千，这里用 8000 当作亮度条满量程，只影响进度条长度。
 */
constexpr uint32_t kAlsFullScale = 8000;

/* ---- 设备 ---- */
/* 屏幕 / 触摸 / 两个传感器都由各自的驱动模块封装，这里只留心跳 LED */
const struct gpio_dt_spec kStatusLed = GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios);

o431::ap3216::Driver &g_light = o431::ap3216::defaultSensor();
o431::aht20::Driver &g_aht = o431::aht20::defaultSensor();

/* ---- UI 对象 / 状态 ---- */
lv_obj_t *g_als_value_label;
lv_obj_t *g_als_bar;
lv_obj_t *g_ps_ir_label;
lv_obj_t *g_temp_label;
lv_obj_t *g_hum_label;
lv_obj_t *g_tap_label;
lv_obj_t *g_touch_label;
lv_obj_t *g_footer_label;
lv_obj_t *g_crosshair;
lv_indev_t *g_pointer;
uint32_t g_taps;
bool g_light_ready;
uint32_t g_light_errors;
bool g_aht_ready;
uint32_t g_aht_errors;

/* 前置声明：buildUi() 里要注册这个点击回调 */
void onTapClicked(lv_event_t *event);

/*
 * 建一个纯装饰对象：不要主题样式、不接收点击、**不参与滚动**。
 *
 * LVGL 的对象默认带 LV_OBJ_FLAG_SCROLLABLE，而屏幕（lv_screen_active()）
 * 本身也是可滚动的：手指在空白处一拖，整个界面就会被拖走。所以每个自建
 * 对象都把这两个标志清掉。
 */
lv_obj_t *createDecorObj(lv_obj_t *parent)
{
	lv_obj_t *obj = lv_obj_create(parent);

	lv_obj_remove_style_all(obj);
	lv_obj_remove_flag(obj, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);

	return obj;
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

	for (size_t i = 0; i < ARRAY_SIZE(kColors); ++i) {
		lv_obj_t *bar = createDecorObj(parent);

		lv_obj_set_size(bar, kBarWidth, kColorBarHeight);
		lv_obj_set_pos(bar, static_cast<int32_t>(i) * kBarWidth, kColorBarTop);
		lv_obj_set_style_bg_color(bar, lv_color_hex(kColors[i]), LV_PART_MAIN);
		lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_MAIN);
	}
}

/* AP3216C 区域：ALS 数值 + 亮度条 + PS/IR */
void createLightSection(lv_obj_t *parent)
{
	lv_obj_t *caption = lv_label_create(parent);

	lv_label_set_text(caption, "AP3216C  light / prox / IR");
	lv_obj_align(caption, LV_ALIGN_TOP_MID, 0, kLightTitleY);
	lv_obj_set_style_text_color(caption, lv_color_hex(0x8B949E), LV_PART_MAIN);

	g_als_value_label = lv_label_create(parent);
	lv_label_set_text(g_als_value_label, "ALS  ----");
	lv_obj_align(g_als_value_label, LV_ALIGN_TOP_MID, 0, kAlsValueY);
	lv_obj_set_style_text_color(g_als_value_label, lv_color_hex(0xE6EDF3), LV_PART_MAIN);
	lv_obj_set_style_text_font(g_als_value_label, &lv_font_montserrat_16, LV_PART_MAIN);

	/* 进度条在这里当作 ALS 的亮度条用 */
	g_als_bar = lv_bar_create(parent);
	lv_obj_set_size(g_als_bar, kPanelWidth - 40, 16);
	lv_obj_align(g_als_bar, LV_ALIGN_TOP_MID, 0, kAlsBarY);
	lv_bar_set_range(g_als_bar, 0, 100);
	lv_bar_set_value(g_als_bar, 0, LV_ANIM_OFF);
	lv_obj_set_style_bg_color(g_als_bar, lv_color_hex(0x30363D), LV_PART_MAIN);
	lv_obj_set_style_bg_color(g_als_bar, lv_color_hex(0xE3B341), LV_PART_INDICATOR);

	g_ps_ir_label = lv_label_create(parent);
	lv_label_set_text(g_ps_ir_label, "PS  ----     IR  ----");
	lv_obj_align(g_ps_ir_label, LV_ALIGN_TOP_MID, 0, kPsIrY);
	lv_obj_set_style_text_color(g_ps_ir_label, lv_color_hex(0x79C0FF), LV_PART_MAIN);
}

/* AHT20 区域：左边温度、右边湿度 */
void createClimateSection(lv_obj_t *parent)
{
	lv_obj_t *caption = lv_label_create(parent);

	lv_label_set_text(caption, "AHT20  temp / RH");
	lv_obj_align(caption, LV_ALIGN_TOP_MID, 0, kClimateTitleY);
	lv_obj_set_style_text_color(caption, lv_color_hex(0x8B949E), LV_PART_MAIN);

	g_temp_label = lv_label_create(parent);
	lv_label_set_text(g_temp_label, "--.- C");
	lv_obj_align(g_temp_label, LV_ALIGN_TOP_LEFT, 16, kClimateValueY);
	lv_obj_set_style_text_color(g_temp_label, lv_color_hex(0xFFA657), LV_PART_MAIN);
	lv_obj_set_style_text_font(g_temp_label, &lv_font_montserrat_16, LV_PART_MAIN);

	g_hum_label = lv_label_create(parent);
	lv_label_set_text(g_hum_label, "--.- RH");
	lv_obj_align(g_hum_label, LV_ALIGN_TOP_RIGHT, -16, kClimateValueY);
	lv_obj_set_style_text_color(g_hum_label, lv_color_hex(0x79C0FF), LV_PART_MAIN);
	lv_obj_set_style_text_font(g_hum_label, &lv_font_montserrat_16, LV_PART_MAIN);
}

void buildUi()
{
	lv_obj_t *screen = lv_screen_active();

	lv_obj_set_style_bg_color(screen, lv_color_hex(0x101820), LV_PART_MAIN);
	/* 屏幕默认可滚动，手指拖动会把整个界面拖走，这里关掉 */
	lv_obj_remove_flag(screen, LV_OBJ_FLAG_SCROLLABLE);

	/* 顶部标题栏 */
	lv_obj_t *header = createDecorObj(screen);

	lv_obj_set_size(header, kPanelWidth, kHeaderHeight);
	lv_obj_set_pos(header, 0, 0);
	lv_obj_set_style_bg_color(header, lv_color_hex(0x1F6FEB), LV_PART_MAIN);
	lv_obj_set_style_bg_opa(header, LV_OPA_COVER, LV_PART_MAIN);

	lv_obj_t *title = lv_label_create(header);

	lv_label_set_text(title, "O431  BRING-UP  TEST");
	lv_obj_set_style_text_color(title, lv_color_white(), LV_PART_MAIN);
	lv_obj_set_style_text_font(title, &lv_font_montserrat_16, LV_PART_MAIN);
	lv_obj_align(title, LV_ALIGN_CENTER, 0, -7);

	lv_obj_t *subtitle = lv_label_create(header);

	lv_label_set_text_fmt(subtitle, "%dx%d  ST7789V2 / FT6336", kPanelWidth, kPanelHeight);
	lv_obj_set_style_text_color(subtitle, lv_color_hex(0xCFE4FF), LV_PART_MAIN);
	lv_obj_align(subtitle, LV_ALIGN_CENTER, 0, 11);

	createColorBars(screen);
	createLightSection(screen);
	createClimateSection(screen);

	/* 触摸测试按钮 */
	lv_obj_t *button = lv_button_create(screen);

	lv_obj_remove_flag(button, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_set_size(button, 150, 36);
	lv_obj_align(button, LV_ALIGN_TOP_MID, 0, kButtonY);
	lv_obj_set_style_bg_color(button, lv_color_hex(0x2EA043), LV_PART_MAIN);
	lv_obj_set_style_text_color(button, lv_color_white(), LV_PART_MAIN);
	lv_obj_add_event_cb(button, onTapClicked, LV_EVENT_CLICKED, nullptr);

	lv_obj_t *button_label = lv_label_create(button);

	lv_label_set_text(button_label, "TAP ME");
	lv_obj_center(button_label);

	/* 底部状态行：左边点击次数，右边触摸坐标 */
	g_tap_label = lv_label_create(screen);
	lv_label_set_text(g_tap_label, "taps 0");
	lv_obj_align(g_tap_label, LV_ALIGN_TOP_LEFT, 10, kStatusLineY);
	lv_obj_set_style_text_color(g_tap_label, lv_color_hex(0xE6EDF3), LV_PART_MAIN);

	g_touch_label = lv_label_create(screen);
	lv_label_set_text(g_touch_label, "touch --, --");
	lv_obj_align(g_touch_label, LV_ALIGN_TOP_RIGHT, -10, kStatusLineY);
	lv_obj_set_style_text_color(g_touch_label, lv_color_hex(0x7EE787), LV_PART_MAIN);

	/* 页脚：LVGL 版本 + 运行时间 */
	g_footer_label = lv_label_create(screen);
	lv_obj_align(g_footer_label, LV_ALIGN_BOTTOM_MID, 0, -6);
	lv_obj_set_style_text_color(g_footer_label, lv_color_hex(0x8B949E), LV_PART_MAIN);
	lv_label_set_text_fmt(g_footer_label, "LVGL %d.%d.%d   up 0 s", LVGL_VERSION_MAJOR,
			      LVGL_VERSION_MINOR, LVGL_VERSION_PATCH);

	/* 跟手的十字圈：最后创建，保证盖在所有控件上面 */
	g_crosshair = createDecorObj(screen);
	lv_obj_set_size(g_crosshair, kCrosshairSize, kCrosshairSize);
	lv_obj_set_style_radius(g_crosshair, LV_RADIUS_CIRCLE, LV_PART_MAIN);
	lv_obj_set_style_border_width(g_crosshair, 3, LV_PART_MAIN);
	lv_obj_set_style_border_color(g_crosshair, lv_color_hex(0xFF4D4D), LV_PART_MAIN);
	lv_obj_set_style_bg_opa(g_crosshair, LV_OPA_TRANSP, LV_PART_MAIN);
	lv_obj_add_flag(g_crosshair, LV_OBJ_FLAG_HIDDEN);
	lv_obj_move_foreground(g_crosshair);
}

/* 按钮点击回调：更新计数并换一个底色，证明 LVGL 事件链是通的 */
void onTapClicked(lv_event_t *event)
{
	static const uint32_t kButtonColors[] = {
		0x2EA043, /* green */
		0x8957E5, /* purple */
		0xDB6D28, /* orange */
		0x1F6FEB, /* blue */
	};

	++g_taps;

	lv_label_set_text_fmt(g_tap_label, "taps %u", g_taps);
	lv_obj_set_style_bg_color(lv_event_get_target_obj(event),
				  lv_color_hex(kButtonColors[g_taps % ARRAY_SIZE(kButtonColors)]),
				  LV_PART_MAIN);
}

/* 读一次 AP3216C，把结果刷到屏幕上 */
void updateLight()
{
	if (!g_light_ready) {
		return;
	}

	o431::ap3216::Sample sample{};
	int ret = g_light.read(&sample);

	if (ret != 0) {
		/* 只在头几次打印，避免总线一直被拉死时刷屏 */
		if (g_light_errors < 3U) {
			LOG_WRN("ap3216c read failed (%d)", ret);
		}
		++g_light_errors;

		lv_label_set_text(g_als_value_label, "ALS  ----");
		lv_label_set_text(g_ps_ir_label, "sensor read error");
		return;
	}

	g_light_errors = 0;

	uint32_t percent = static_cast<uint32_t>(sample.als) * 100U / kAlsFullScale;

	if (percent > 100U) {
		percent = 100U;
	}

	lv_label_set_text_fmt(g_als_value_label, "ALS  %u", sample.als);
	lv_bar_set_value(g_als_bar, static_cast<int32_t>(percent), LV_ANIM_OFF);
	lv_label_set_text_fmt(g_ps_ir_label, "PS  %u     IR  %u", sample.ps, sample.ir);
}

/* AHT20 出错时的显示 + 限流日志 */
void reportClimateError(int err)
{
	if (g_aht_errors < 3U) {
		LOG_WRN("aht20 read failed (%d)", err);
	}
	++g_aht_errors;

	lv_label_set_text(g_temp_label, "--.- C");
	lv_label_set_text(g_hum_label, "--.- RH");
}

/*
 * AHT20 更新分两拍做：这一拍发 0xAC 触发测量，下一拍再读结果。转换只需要
 * 80ms，但如果在 LVGL 定时器回调里 k_msleep(80) 会让触摸跟手和界面刷新都
 * 卡顿，所以拆成两拍。定时器 250ms 一拍 → 实际每 500ms 出一个新值（2Hz），
 * 与引脚文档 §2.7「2~4Hz 足够」一致。
 */
void updateClimate()
{
	static bool measuring;

	if (!g_aht_ready) {
		return;
	}

	if (!measuring) {
		int ret = g_aht.trigger();

		if (ret != 0) {
			reportClimateError(ret);
			return;
		}

		measuring = true;
		return;
	}

	o431::aht20::Sample sample{};
	int ret = g_aht.read(&sample);

	if (ret == -EBUSY) {
		/* 还在转换，下一拍再读 */
		return;
	}

	measuring = false;

	if (ret != 0) {
		reportClimateError(ret);
		return;
	}

	g_aht_errors = 0;

	/*
	 * 显示成「整数 + 一位小数」，不依赖浮点 printf（LVGL 内置的
	 * snprintf 不一定打开了 LV_USE_FLOAT）。
	 */
	int32_t t10 = static_cast<int32_t>(sample.temperature_c * 10.0f +
					   (sample.temperature_c >= 0.0f ? 0.5f : -0.5f));
	int32_t h10 = static_cast<int32_t>(sample.humidity_percent * 10.0f + 0.5f);
	int32_t t_frac = t10 % 10;

	if (t_frac < 0) {
		t_frac = -t_frac;
	}

	lv_label_set_text_fmt(g_temp_label, "%d.%d C", t10 / 10, t_frac);
	lv_label_set_text_fmt(g_hum_label, "%d.%d RH", h10 / 10, h10 % 10);

	if (!sample.crc_ok) {
		LOG_WRN_ONCE("aht20 CRC mismatch");
	}
}

/* 40ms 采样一次触摸：十字圈跟手 + 刷新坐标 */
void touchTick(lv_timer_t *timer)
{
	ARG_UNUSED(timer);

	if (g_pointer == nullptr) {
		return;
	}

	if (lv_indev_get_state(g_pointer) != LV_INDEV_STATE_PRESSED) {
		lv_obj_add_flag(g_crosshair, LV_OBJ_FLAG_HIDDEN);
		return;
	}

	lv_point_t point;

	lv_indev_get_point(g_pointer, &point);

	/* 贴边时把圈夹在屏内：既不会跑到屏外，也不会把内容区撑大 */
	int32_t x = CLAMP(point.x - kCrosshairSize / 2, 0, kPanelWidth - kCrosshairSize);
	int32_t y = CLAMP(point.y - kCrosshairSize / 2, 0, kPanelHeight - kCrosshairSize);

	lv_obj_remove_flag(g_crosshair, LV_OBJ_FLAG_HIDDEN);
	lv_obj_set_pos(g_crosshair, x, y);
	lv_label_set_text_fmt(g_touch_label, "touch %d, %d", point.x, point.y);
}

/* AHT20 的独立节拍：触发/读取交替，见 updateClimate() */
void climateTick(lv_timer_t *timer)
{
	ARG_UNUSED(timer);

	updateClimate();
}

/* 每 500ms：秒表 + 光感刷新 + 核心板 LED 心跳 */
void statusTick(lv_timer_t *timer)
{
	static uint32_t ticks;

	ARG_UNUSED(timer);

	++ticks;

	lv_label_set_text_fmt(g_footer_label, "LVGL %d.%d.%d   up %u s", LVGL_VERSION_MAJOR,
			      LVGL_VERSION_MINOR, LVGL_VERSION_PATCH, ticks / 2U);

	updateLight();

	if (gpio_is_ready_dt(&kStatusLed)) {
		(void)gpio_pin_toggle_dt(&kStatusLed);
	}
}

/* 初始化 AP3216C（复位 + 打开 ALS/PS/IR 三通道） */
void initLight()
{
	if (!device_is_ready(g_light.i2c())) {
		LOG_ERR("ap3216c bus %s is not ready", g_light.i2c()->name);
		return;
	}

	int ret = g_light.init();

	if (ret != 0) {
		LOG_WRN("ap3216c init failed (%d)", ret);
		return;
	}

	g_light_ready = true;
	LOG_INF("ap3216c ready at 0x%02x on %s", g_light.address(), g_light.i2c()->name);
}

/* 初始化 AHT20（上电等待 + 0xBE 校准） */
void initClimate()
{
	if (!device_is_ready(g_aht.i2c())) {
		LOG_ERR("aht20 bus %s is not ready", g_aht.i2c()->name);
		return;
	}

	int ret = g_aht.init();

	if (ret != 0) {
		LOG_WRN("aht20 init failed (%d)", ret);
		return;
	}

	g_aht_ready = true;
	LOG_INF("aht20 ready at 0x%02x on %s", g_aht.address(), g_aht.i2c()->name);
}

} /* namespace */

auto main() -> int
{
	LOG_INF("O431 bring-up: ST7789V2 %dx%d + FT6336 + AP3216C + AHT20", kPanelWidth,
		kPanelHeight);

	/* 屏幕（src/hardware/st7789v2）：就绪检查 + 点亮 + 打开背光 */
	if (o431::st7789::defaultPanel().init(o431::st7789::kDefaultBrightness) != 0) {
		LOG_ERR("panel init failed");
	}

	/* 触摸（src/hardware/ft6336）：探芯片 + 建 LVGL 指针输入设备 */
	o431::ft6336::Touch &touch = o431::ft6336::defaultTouch();

	if (touch.init() != 0) {
		LOG_WRN("touch unavailable, UI stays display-only");
	} else {
		g_pointer = touch.createLvglIndev();
		if (g_pointer == nullptr) {
			LOG_WRN("cannot create LVGL pointer input device");
		}
	}

	/* 两个传感器（src/hardware/ap3216、src/hardware/aht20） */
	initLight();
	initClimate();

	if (gpio_is_ready_dt(&kStatusLed)) {
		(void)gpio_pin_configure_dt(&kStatusLed, GPIO_OUTPUT_INACTIVE);
	}

	buildUi();
	updateLight();
	updateClimate();

	lv_timer_create(statusTick, kStatusPeriodMs, nullptr);
	lv_timer_create(climateTick, kClimatePeriodMs, nullptr);
	lv_timer_create(touchTick, kTouchPeriodMs, nullptr);

	while (true) {
		lv_timer_handler();
		k_msleep(10);
	}

	return 0;
}
