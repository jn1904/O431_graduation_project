/*
 * O431 —— 本地设备主控（STM32F407VET6 + 2.0" 屏）应用入口
 *
 * 本文件只做两件事：
 *   1. 把各外设驱动初始化好，周期性地从传感器读数；
 *   2. 把数据填进 o431::ui::EnvData，交给仪表盘页面（src/ui/dashboard）。
 *
 * 驱动都在 src/hardware/ 下，一芯片一目录：
 *   st7789v2  屏（寄存器级初始化在 devicetree 的 st7789v@0 节点，由 Zephyr
 *             的 st7789v + mipi-dbi 驱动执行；本模块负责点亮/背光/命令直通）
 *   ft6336    触摸（直接读写寄存器，坐标轴映射在驱动里）
 *   ap3216    环境光/接近/红外
 *   aht20     温湿度
 *   mlx90642  32x24 热阵列（一帧 1.5KB，独占一个采样线程）
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <aht20.h>
#include <ap3216.h>
#include <dashboard.h>
#include <ft6336.h>
#include <mlx90642.h>
#include <st7789.h>
#include <telemetry.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <math.h>

/*
 * LVGL 的公共头文件没有统一的 extern "C" 包装，从 C++ 里显式按 C 链接包含，
 * 避免符号被 C++ 名字改编。
 */
extern "C" {
#include <lvgl.h>
}

LOG_MODULE_REGISTER(o431_app, CONFIG_DISPLAY_LOG_LEVEL);

namespace {

/* ---------------- 节拍 ---------------- */
constexpr uint32_t kUiPeriodMs = 500;      /* 仪表盘刷新 */
constexpr uint32_t kClimatePeriodMs = 250; /* AHT20：触发/读取交替 → 2Hz */
constexpr uint32_t kMlxSamplePeriodMs = 400;
constexpr uint32_t kKeyPollMs = 30; /* 板载 KEY1 轮询/消抖 */
constexpr int kMlxThreadPriority = 5; /* 可抢占，低于主线程 */

/* AP3216C 的 ALS 是原始计数，不是 lx；这里用常见近似系数换算（需按实际标定） */
constexpr float kAlsToLux = 0.35f;

/* MLX90642 初检体温：只把 30~45°C 的「最热像素」当作目标，否则视为画面里没人 */
constexpr float kBodyMinC = 30.0f;
constexpr float kBodyMaxC = 45.0f;

/* ---------------- 设备 ---------------- */
const struct gpio_dt_spec kStatusLed = GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios);
/* 板载用户按键 KEY1 = PA0（低电平按下）：单击切换屏幕浅色/深色主题 */
/* 注意 zephyr,user 节点没有 label，要用 DT_PATH(zephyr_user) 引用 */
const struct gpio_dt_spec kKey1 = GPIO_DT_SPEC_GET(DT_PATH(zephyr_user), key1_gpios);

o431::ap3216::Driver &g_light = o431::ap3216::defaultSensor();
o431::aht20::Driver &g_aht = o431::aht20::defaultSensor();

/* 板间遥测链路：USART2 -> ESP32-CAM -> 后端 /api/telemetry/upload */
o431::telemetry::Link &g_tel = o431::telemetry::defaultLink();

bool g_light_ready;
bool g_aht_ready;
bool g_tel_ready;

/* AHT20 两拍测量得到的最近一次结果 */
struct AirSample {
	float temperature_c = NAN;
	float humidity_rh = NAN;
};

AirSample g_air;
bool g_air_valid;

/* 环境光（近似 lx） */
float g_light_lx = NAN;

/* ---------------- 热阵列采样 ---------------- */

/* 采样线程写、界面线程读，用互斥量保护 */
struct MlxSnapshot {
	float max_c;
	float chip_c;
	uint16_t frames;
	bool valid;
};

K_MUTEX_DEFINE(g_mlx_lock);
MlxSnapshot g_mlx;
o431::mlx90642::Frame g_mlx_frame; /* 采样线程私有工作缓冲 */
K_THREAD_STACK_DEFINE(g_mlx_stack, 3072);
struct k_thread g_mlx_thread_data;

/*
 * 热阵列采样线程。
 *
 * 一帧 1536 字节，400kHz 下约 35ms —— 放在 LVGL 回调里会让界面明显卡顿，
 * 所以单独一个线程：等 READY → 整帧读入 → 算统计 → 存快照，界面只读快照。
 */
void mlxSampleThread(void *, void *, void *)
{
	o431::mlx90642::Driver &sensor = o431::mlx90642::defaultSensor();

	if (sensor.init() != 0) {
		LOG_ERR("MLX90642 unavailable, body temperature disabled");
		return;
	}

	uint16_t frames = 0;

	while (true) {
		/* 等一帧新数据（最长 1s，超时就再等） */
		if (sensor.waitForFrame(K_MSEC(1000)) != 0) {
			LOG_WRN_ONCE("MLX90642: no new frame within 1s");
			continue;
		}

		if (sensor.readFrame(&g_mlx_frame) != 0) {
			LOG_WRN_ONCE("MLX90642: frame read failed");
			continue;
		}

		const o431::mlx90642::Frame::Stats stats = g_mlx_frame.stats();
		float chip = 0.0f;

		(void)sensor.readSensorTemp(&chip);
		++frames;

		k_mutex_lock(&g_mlx_lock, K_FOREVER);
		g_mlx.max_c = stats.max_c;
		g_mlx.chip_c = chip;
		g_mlx.frames = frames;
		g_mlx.valid = (stats.valid_pixels > 0U);
		k_mutex_unlock(&g_mlx_lock);

		/* 板间遥测：整帧 32x24（1549 字节）发给 ESP32-CAM。
		 * 在采样线程里发，阻塞 34ms 也不影响 UI（UI 在更高优先级线程）。 */
		if (g_tel_ready) {
			(void)g_tel.sendThermal(g_mlx_frame,
						static_cast<uint32_t>(k_uptime_get()));
		}

		k_msleep(kMlxSamplePeriodMs);
	}
}

/* ---------------- 初始化 ---------------- */

void initLight()
{
	if (!device_is_ready(g_light.i2c())) {
		LOG_ERR("ap3216c bus %s is not ready", g_light.i2c()->name);
		return;
	}

	if (g_light.init() != 0) {
		LOG_WRN("ap3216c init failed");
		return;
	}

	g_light_ready = true;
	LOG_INF("ap3216c ready at 0x%02x on %s", g_light.address(), g_light.i2c()->name);
}

void initClimate()
{
	if (!device_is_ready(g_aht.i2c())) {
		LOG_ERR("aht20 bus %s is not ready", g_aht.i2c()->name);
		return;
	}

	if (g_aht.init() != 0) {
		LOG_WRN("aht20 init failed");
		return;
	}

	g_aht_ready = true;
	LOG_INF("aht20 ready at 0x%02x on %s", g_aht.address(), g_aht.i2c()->name);
}

/* ---------------- AHT20 两拍测量 ----------------
 * 转换要 80ms；在 LVGL 回调里 sleep 会卡住界面，所以这一拍发触发命令、
 * 下一拍（250ms 后）再读结果。
 */
void climateTick(lv_timer_t *timer)
{
	ARG_UNUSED(timer);

	static bool measuring;

	if (!g_aht_ready) {
		return;
	}

	if (!measuring) {
		measuring = (g_aht.trigger() == 0);
		return;
	}

	o431::aht20::Sample sample{};
	int ret = g_aht.read(&sample);

	if (ret == -EBUSY) {
		return; /* 还在转换，下一拍再读 */
	}

	measuring = false;

	if (ret != 0) {
		g_air_valid = false;
		LOG_WRN_ONCE("aht20 read failed");
		return;
	}

	g_air.temperature_c = sample.temperature_c;
	g_air.humidity_rh = sample.humidity_percent;
	g_air_valid = true;
}

/* 读一次环境光，换算成 lx（近似） */
void sampleLight()
{
	if (!g_light_ready) {
		g_light_lx = NAN;
		return;
	}

	o431::ap3216::Sample sample{};
	int ret = g_light.read(&sample);

	if (ret != 0) {
		g_light_lx = NAN;
		return;
	}

	g_light_lx = static_cast<float>(sample.als) * kAlsToLux;
}

/* 把热阵列快照换算成「初检体温」：取最热像素，超范围视为画面内没有目标 */
float bodyFromMlx()
{
	MlxSnapshot snap;

	k_mutex_lock(&g_mlx_lock, K_FOREVER);
	snap = g_mlx;
	k_mutex_unlock(&g_mlx_lock);

	if (!snap.valid) {
		return NAN;
	}
	if (snap.max_c < kBodyMinC || snap.max_c > kBodyMaxC) {
		return NAN; /* 画面里没有明显的人体目标 */
	}

	return snap.max_c;
}

/* ---------------- 仪表盘刷新 ---------------- */

void uiTick(lv_timer_t *timer)
{
	ARG_UNUSED(timer);

	sampleLight();

	o431::ui::EnvData data;

	data.temperature_c = g_air_valid ? g_air.temperature_c : NAN;
	data.humidity_rh = g_air_valid ? g_air.humidity_rh : NAN;
	data.light_lx = g_light_lx;
	data.body_c = bodyFromMlx();
	/* MQ-2 还没接（引脚文档里 PA1/PA2 已预留），先给 NAN，页面显示"无数据" */
	data.gas_ppm = NAN;
	data.uptime_s = static_cast<uint32_t>(k_uptime_get() / 1000);
	/* 在线状态暂用「传感器是否正常」代替，后续接 ESP32-CAM 链路 */
	data.online = g_air_valid && g_light_ready;

	o431::ui::updateDashboard(data);

	/* 环境数据帧（12 字节负载，2Hz）：和 UI 刷新同频 */
	if (g_tel_ready && g_air_valid) {
		o431::telemetry::EnvSample env{};

		env.temp_centi = static_cast<int16_t>(
			g_air.temperature_c * 100.0f + (g_air.temperature_c >= 0.0f ? 0.5f : -0.5f));
		env.humidity_centi =
			static_cast<uint16_t>(g_air.humidity_rh * 100.0f + 0.5f);
		env.gas_raw = 0; /* MQ-2 还没接 */
		env.buzzer = 0;
		env.valid = true;
		(void)g_tel.sendEnv(env, static_cast<uint32_t>(k_uptime_get()));
	}

	if (gpio_is_ready_dt(&kStatusLed)) {
		(void)gpio_pin_toggle_dt(&kStatusLed);
	}
}

/* KEY1 轮询：30ms 一次，连续两次同样电平才认，按下沿触发一次主题切换 */
void keyTick(lv_timer_t *timer)
{
	ARG_UNUSED(timer);

	static bool last_pressed;
	static uint8_t stable;
	const bool pressed = (gpio_pin_get_dt(&kKey1) > 0); /* ACTIVE_LOW：1 = 按下 */

	if (pressed == last_pressed) {
		stable = 0;
		return;
	}
	if (++stable < 2) {
		return;
	}

	stable = 0;
	last_pressed = pressed;

	if (pressed) {
		o431::ui::toggleTheme();
	}
}

} /* namespace */

auto main() -> int
{
	LOG_INF("O431 env monitor: ST7789V2 + FT6336 + AP3216C + AHT20 + MLX90642");

	/* 屏幕：就绪检查 + 点亮 + 打开背光 */
	const bool panel_ok =
		(o431::st7789::defaultPanel().init(o431::st7789::kDefaultBrightness) == 0);

	if (!panel_ok) {
		LOG_ERR("panel init failed (check SPI wiring / panel)");
	}

	/* 触摸：探芯片 + 建 LVGL 指针输入设备（本页暂无交互，留给后续页面） */
	o431::ft6336::Touch &touch = o431::ft6336::defaultTouch();

	if (touch.init() != 0) {
		LOG_WRN("touch unavailable");
	} else if (touch.createLvglIndev() == nullptr) {
		LOG_WRN("cannot create LVGL pointer input device");
	}

	/* 环境光 + 温湿度 */
	initLight();
	initClimate();

	/* 板间遥测：对端（ESP32-CAM）不在线也只是发不出去，不影响本机功能 */
	if (g_tel.init() == 0) {
		g_tel_ready = true;
		LOG_INF("telemetry link ready: USART2 @ %u 8N1 -> ESP32-CAM",
			static_cast<unsigned>(o431::telemetry::kBaudrate));
	} else {
		LOG_WRN("telemetry link unavailable (USART2), 板间遥测关闭");
	}

	if (gpio_is_ready_dt(&kStatusLed)) {
		(void)gpio_pin_configure_dt(&kStatusLed, GPIO_OUTPUT_INACTIVE);
	}

	/* 板载按键 KEY1：输入（内部上拉，低电平按下） */
	if (gpio_is_ready_dt(&kKey1)) {
		(void)gpio_pin_configure_dt(&kKey1, GPIO_INPUT);
	} else {
		LOG_WRN("KEY1 gpio not ready, button disabled");
	}

	/*
	 * LVGL 由 Zephyr 集成层在 SYS_INIT 阶段初始化，但它一旦发现 /zephyr,display
	 * 对应的设备没就绪就会提前 return —— 此时 lv_init() 和内存池都还没初始化，
	 * 再调 lv_* 会在堆分配里拿到野指针踩 BUS FAULT。所以这里挡一道。
	 */
	if (!panel_ok || !lv_is_initialized()) {
		LOG_ERR("UI disabled: display or LVGL not ready, heartbeat only");

		while (true) {
			if (gpio_is_ready_dt(&kStatusLed)) {
				(void)gpio_pin_toggle_dt(&kStatusLed);
			}
			k_msleep(500);
		}
	}

	/* 建页面并先刷一帧（还没数据，显示 "----" / "无数据"） */
	o431::ui::createDashboard();
	uiTick(nullptr);

	/* 热阵列交给独立线程，避免 1.5KB 帧读卡住界面 */
	k_thread_create(&g_mlx_thread_data, g_mlx_stack, K_THREAD_STACK_SIZEOF(g_mlx_stack),
			mlxSampleThread, nullptr, nullptr, nullptr, kMlxThreadPriority, 0, K_NO_WAIT);
	k_thread_name_set(&g_mlx_thread_data, "mlx90642");

	lv_timer_create(uiTick, kUiPeriodMs, nullptr);
	lv_timer_create(climateTick, kClimatePeriodMs, nullptr);
	lv_timer_create(keyTick, kKeyPollMs, nullptr);

	while (true) {
		lv_timer_handler();
		k_msleep(10);
	}

	return 0;
}
