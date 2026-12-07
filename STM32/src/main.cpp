// O431 本地设备主控：初始化各外设、周期采样，把数据填进 ui::EnvData 交给仪表盘
// SPDX-License-Identifier: Apache-2.0

#include <ap3216.h>
#include <buzzer.h>
#include <dashboard.h>
#include <ft6336.h>
#include <mlx90642.h>
#include <mq5.h>
#include <st7789.h>
#include <telemetry.h>
#include <ws2812.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <math.h>

// LVGL 公共头无统一 extern "C" 包装，从 C++ 显式按 C 链接包含
extern "C" {
#include <lvgl.h>
}

LOG_MODULE_REGISTER(o431_app, CONFIG_DISPLAY_LOG_LEVEL);

namespace {

/* ---------------- 节拍 ---------------- */
constexpr uint32_t kUiPeriodMs = 500;             /* 仪表盘刷新（气体采样同频） */
constexpr uint32_t kClimateSamplePeriodMs = 500;  /* AHT20 采样一轮 → 2Hz */
constexpr uint32_t kClimateConvertMs = 80;        /* 上游 fetch 内固定的转换等待 */
constexpr uint32_t kMlxSamplePeriodMs = 400;
constexpr uint32_t kKeyPollMs = 30; /* 板载 KEY1 轮询/消抖 */
constexpr int kSampleThreadPriority = 5; /* 传感器采样线程：可抢占，低于主线程 */

// 气体报警阈值（ppm）：与 dashboard.cpp updateGas() 一致（<50 安全、50~200 预警、≥200 报警）
constexpr float kGasWarnPpm = 50.0f;
constexpr float kGasAlarmPpm = 200.0f;
/* 预警时的断续鸣叫：亮/停各 500ms（UI 节拍就是 500ms，取整拍） */
constexpr uint32_t kGasWarnBeepHalfMs = 500;

/* AP3216C 的 ALS 是原始计数，不是 lx；这里用常见近似系数换算（需按实际标定） */
constexpr float kAlsToLux = 0.35f;

/* MLX90642 初检体温：只把 30~45°C 的「最热像素」当作目标，否则视为画面里没人 */
constexpr float kBodyMinC = 30.0f;
constexpr float kBodyMaxC = 45.0f;

/* ---------------- 设备 ---------------- */
const struct gpio_dt_spec kStatusLed = GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios);
// 扩展板 3 键（低电平按下）：KEY1=PA0 切主题，KEY2=PE8 手动报警/静音，KEY3=PC13 亮度/熄屏
const struct gpio_dt_spec kKey1 = GPIO_DT_SPEC_GET(DT_PATH(zephyr_user), key1_gpios);
const struct gpio_dt_spec kKey2 = GPIO_DT_SPEC_GET(DT_PATH(zephyr_user), key2_gpios);
const struct gpio_dt_spec kKey3 = GPIO_DT_SPEC_GET(DT_PATH(zephyr_user), key3_gpios);

o431::ap3216::Driver &g_light = o431::ap3216::defaultSensor();
o431::mq5::Gas &g_gas = o431::mq5::defaultGas();
o431::buzzer::Buzzer &g_buzzer = o431::buzzer::defaultBuzzer();

/* AHT20：POST_KERNEL 阶段由上游 dht20 驱动完成上电等待与状态初始化 */
const struct device *const kAht = DEVICE_DT_GET(DT_NODELABEL(aht20));

/* 板间遥测链路：USART2 -> ESP32-CAM -> 后端 /api/telemetry/upload */
o431::telemetry::Link &g_tel = o431::telemetry::defaultLink();

bool g_light_ready;
bool g_gas_ready;
bool g_buzzer_ready;
bool g_tel_ready;

/* ---------------- 可由下行指令修改的运行期设置 ---------------- */
float g_body_low_c = 36.0f;
float g_body_high_c = 37.2f;
bool g_time_valid;
int64_t g_local_epoch_offset_ms;
int64_t g_manual_alarm_until_ms;
int64_t g_buzzer_mute_until_ms;
int64_t g_buzzer_test_until_ms;
uint8_t g_brightness_percent = o431::st7789::kDefaultBrightness;
bool g_display_on = true;

constexpr uint32_t kManualAlarmDefaultSec = 10;
constexpr uint32_t kBuzzerMuteSec = 5 * 60;

/* 气体最近一次采样（只在 uiTick 里读写，不需要加锁） */
o431::mq5::Sample g_gas_sample;

// MQ-5 输入模式：当前载板把模块 DO 接到 PA1（调试），默认 DO 低电平报警，可切回 AO
bool g_gas_do_mode = true;
bool g_gas_do_active_low = true;

/* AHT20 采样线程写、UI 线程读，用互斥量保护（与下面热阵列快照同一模式） */
struct AirSample {
	float temperature_c = NAN;
	float humidity_rh = NAN;
};

K_MUTEX_DEFINE(g_air_lock);
AirSample g_air;
bool g_air_valid;
K_THREAD_STACK_DEFINE(g_climate_stack, 2048);
struct k_thread g_climate_thread_data;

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

// 热阵列采样线程：一帧 1536 字节约 35ms，单独线程读帧+统计+存快照，界面只读快照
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

		// 板间遥测：整帧 32x24（1549 字节）发给 ESP32-CAM，在采样线程里发不卡 UI
		if (g_tel_ready) {
			const int tx = g_tel.sendThermal(g_mlx_frame,
							static_cast<uint32_t>(k_uptime_get()));
			if (tx != 0) {
				LOG_WRN_ONCE("thermal tx failed (%d)", tx);
			}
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
	/* 上游驱动已在 POST_KERNEL 里做完初始化，这里只确认设备就绪 */
	if (!device_is_ready(kAht)) {
		LOG_ERR("aht20 device %s not ready, climate data disabled", kAht->name);
		return;
	}

	LOG_INF("aht20 ready: %s (upstream sensor driver)", kAht->name);
}

void initGas()
{
	if (g_gas.init() != 0) {
		LOG_WRN("mq5 gas sensor unavailable");
		return;
	}

	g_gas_ready = true;
	g_gas.setInputMode(g_gas_do_mode, g_gas_do_active_low);
	LOG_INF("mq5 ready (PA1 / ADC1_IN1, %s mode)", g_gas_do_mode ? "DO" : "AO");
}

void initBuzzer()
{
	if (g_buzzer.init() != 0) {
		LOG_WRN("buzzer unavailable, gas alarm will be silent");
		return;
	}

	g_buzzer_ready = true;
}

// AHT20 采样线程：上游 fetch 一体阻塞（触发+睡 80ms+读），单独线程存快照；一轮 500ms = 2Hz
void climateSampleThread(void *, void *, void *)
{
	if (!device_is_ready(kAht)) {
		LOG_ERR("aht20 not ready, climate thread exits");
		return;
	}

	while (true) {
		sensor_value temp{};
		sensor_value hum{};
		int ret = sensor_sample_fetch(kAht); /* 单参版本 = SENSOR_CHAN_ALL */

		if (ret == 0) {
			ret = sensor_channel_get(kAht, SENSOR_CHAN_AMBIENT_TEMP, &temp);
		}
		if (ret == 0) {
			ret = sensor_channel_get(kAht, SENSOR_CHAN_HUMIDITY, &hum);
		}

		k_mutex_lock(&g_air_lock, K_FOREVER);

		if (ret == 0) {
			g_air.temperature_c = static_cast<float>(temp.val1) + temp.val2 / 1.0e6f;
			g_air.humidity_rh = static_cast<float>(hum.val1) + hum.val2 / 1.0e6f;
			g_air_valid = true;
		} else {
			g_air_valid = false;
			LOG_WRN_ONCE("aht20 fetch failed (%d)", ret);
		}

		k_mutex_unlock(&g_air_lock);

		k_msleep(kClimateSamplePeriodMs - kClimateConvertMs);
	}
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

/* 采一次 MQ-5（ADC 单次转换，几十 µs，放 uiTick 里没问题） */
void sampleGas()
{
	if (!g_gas_ready) {
		return;
	}

	o431::mq5::Sample sample{};

	(void)g_gas.read(&sample); /* 失败时 sample.valid = false */
	g_gas_sample = sample;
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

/* ---------------- 下行指令 ---------------- */

void setDisplayBrightness(uint8_t percent)
{
	g_brightness_percent = percent;
	if (g_display_on) {
		(void)o431::st7789::defaultPanel().setBrightness(percent);
	}
}

void handleCommand(const o431_cmd_payload_t &cmd)
{
	o431_ack_payload_t ack{};

	ack.seq = cmd.seq;
	ack.opcode = cmd.opcode;
	ack.status = O431_ACK_OK;

	switch (cmd.opcode) {
	case O431_CMD_SET_BODY_TEMP: {
		const int32_t lo = cmd.arg0;
		const int32_t hi = cmd.arg1;

		if (lo < 3000 || hi > 4500 || lo >= hi) {
			ack.status = O431_ACK_BAD_ARG;
			break;
		}
		g_body_low_c = static_cast<float>(lo) / 100.0f;
		g_body_high_c = static_cast<float>(hi) / 100.0f;
		o431::ui::setBodyThresholds(g_body_low_c, g_body_high_c);
		ack.value0 = lo;
		ack.value1 = hi;
		break;
	}
	case O431_CMD_MANUAL_ALARM: {
		if (cmd.arg0 != 0) {
			int32_t secs = (cmd.arg1 > 0) ? cmd.arg1
						     : static_cast<int32_t>(kManualAlarmDefaultSec);

			if (secs > 600) {
				secs = 600;
			}
			g_manual_alarm_until_ms = k_uptime_get() + static_cast<int64_t>(secs) * 1000;
			g_buzzer_mute_until_ms = 0;
			ack.value0 = 1;
			ack.value1 = secs;
		} else {
			g_manual_alarm_until_ms = 0;
			ack.value0 = 0;
		}
		break;
	}
	case O431_CMD_SET_TIME: {
		const int64_t epoch = cmd.arg0;
		const int32_t tz_min = cmd.arg1;

		if (epoch < 1577836800LL || tz_min < -1440 || tz_min > 1440) {
			ack.status = O431_ACK_BAD_ARG;
			break;
		}
		g_local_epoch_offset_ms =
			epoch * 1000 + static_cast<int64_t>(tz_min) * 60000 - k_uptime_get();
		g_time_valid = true;
		ack.value0 = cmd.arg0;
		LOG_INF("time sync: epoch=%u tz=%d", static_cast<unsigned>(epoch), tz_min);
		break;
	}
	case O431_CMD_SET_BRIGHTNESS: {
		int32_t p = cmd.arg0;

		if (p < 0) {
			p = 0;
		}
		if (p > 100) {
			p = 100;
		}
		g_display_on = true;
		setDisplayBrightness(static_cast<uint8_t>(p));
		ack.value0 = p;
		break;
	}
	case O431_CMD_SET_THEME:
		o431::ui::setDarkTheme(cmd.arg0 != 0);
		ack.value0 = (cmd.arg0 != 0) ? 1 : 0;
		break;
	case O431_CMD_BUZZER_TEST: {
		int32_t secs = cmd.arg0;

		if (secs < 0) {
			secs = 0;
		}
		if (secs > 60) {
			secs = 60;
		}
		g_buzzer_test_until_ms =
			(secs > 0) ? k_uptime_get() + static_cast<int64_t>(secs) * 1000 : 0;
		ack.value0 = secs;
		break;
	}
	case O431_CMD_SET_GAS_MODE:
		g_gas_do_mode = (cmd.arg0 != 0);
		g_gas_do_active_low = (cmd.arg1 != 0);
		g_gas.setInputMode(g_gas_do_mode, g_gas_do_active_low);
		ack.value0 = g_gas_do_mode ? 1 : 0;
		ack.value1 = g_gas_do_active_low ? 1 : 0;
		break;
	case O431_CMD_QUERY_SETTINGS:
		ack.value0 = static_cast<int32_t>(g_body_low_c * 100.0f + 0.5f);
		ack.value1 = static_cast<int32_t>(g_body_high_c * 100.0f + 0.5f);
		break;
	default:
		ack.status = O431_ACK_BAD_OPCODE;
		break;
	}

	const int ret = g_tel.sendAck(ack, static_cast<uint32_t>(k_uptime_get()));

	if (ret != 0) {
		LOG_WRN("ack tx failed (%d)", ret);
	}
}

/* ---------------- 仪表盘刷新 ---------------- */

void uiTick(lv_timer_t *timer)
{
	ARG_UNUSED(timer);

	sampleLight();
	sampleGas();

	/* 温湿度快照（采样线程在背后写，这里一次性拷出来） */
	AirSample air;
	bool air_valid;

	k_mutex_lock(&g_air_lock, K_FOREVER);
	air = g_air;
	air_valid = g_air_valid;
	k_mutex_unlock(&g_air_lock);

	const bool gas_valid = g_gas_ready && g_gas_sample.valid;
	float gas_ppm = NAN;

	if (gas_valid) {
		if (g_gas_sample.digital) {
			/* DO 只有开/关两态，映射到报警/正常阈值，复用现有蜂鸣器/LED/UI */
			gas_ppm = g_gas_sample.alarm ? kGasAlarmPpm : 0.0f;
		} else {
			gas_ppm = g_gas_sample.ppm;
		}
	}

	const int64_t now = k_uptime_get();
	const bool manual_alarm = g_manual_alarm_until_ms > now;
	const bool buzzer_test = g_buzzer_test_until_ms > now;
	const bool muted = g_buzzer_mute_until_ms > now;

	// 气体报警联动：≥200 连续鸣、50~200 断续鸣（500ms 响/500ms 停）；静音只关物理输出
	uint8_t alarm_state = O431_ALARM_NONE;
	bool alarm_active = false;
	bool warn_active = false;

	if (gas_valid) {
		if (gas_ppm >= kGasAlarmPpm) {
			alarm_state = O431_ALARM_ALARM;
			alarm_active = true;
		} else if (gas_ppm >= kGasWarnPpm) {
			alarm_state = O431_ALARM_WARN;
			warn_active = true;
		}
	}
	if (manual_alarm) {
		alarm_state = O431_ALARM_ALARM;
		alarm_active = true;
		warn_active = false;
	}

	bool buzzer_on = false;

	if (alarm_active) {
		buzzer_on = true;
	} else if (warn_active) {
		buzzer_on = ((now / kGasWarnBeepHalfMs) % 2) == 0;
	}
	if (buzzer_test) {
		buzzer_on = true;
	}
	if (muted && !manual_alarm && !buzzer_test) {
		buzzer_on = false;
	}

	if (g_buzzer_ready) {
		g_buzzer.set(buzzer_on);
	}

	/* WS2812 状态灯：绿=正常、黄=预警、红闪=报警；无传感器数据时熄灭 */
	o431::ws2812::State led_state = o431::ws2812::State::Off;

	if (alarm_state == O431_ALARM_ALARM) {
		led_state = o431::ws2812::State::Alarm;
	} else if (alarm_state == O431_ALARM_WARN) {
		led_state = o431::ws2812::State::Warn;
	} else if (gas_valid) {
		led_state = o431::ws2812::State::Normal;
	}
	o431::ws2812::update(led_state, static_cast<uint32_t>(now));

	o431::ui::EnvData data;

	data.temperature_c = air_valid ? air.temperature_c : NAN;
	data.humidity_rh = air_valid ? air.humidity_rh : NAN;
	data.light_lx = g_light_lx;
	data.body_c = bodyFromMlx();
	data.gas_ppm = gas_ppm;
	data.uptime_s = static_cast<uint32_t>(now / 1000);
	if (g_time_valid) {
		const int64_t local_ms = now + g_local_epoch_offset_ms;

		data.clock_valid = true;
		data.clock_s = static_cast<uint32_t>(local_ms / 1000);
	}
	/* 在线状态暂用「传感器是否正常」代替，后续接 ESP32-CAM 链路 */
	data.online = air_valid && g_light_ready;

	o431::ui::updateDashboard(data);

	/* 环境数据帧（12 字节负载，2Hz）：和 UI 刷新同频 */
	if (g_tel_ready && air_valid) {
		o431::telemetry::EnvSample env{};

		env.temp_centi = static_cast<int16_t>(
			air.temperature_c * 100.0f + (air.temperature_c >= 0.0f ? 0.5f : -0.5f));
		env.humidity_centi =
			static_cast<uint16_t>(air.humidity_rh * 100.0f + 0.5f);
		env.gas_raw = gas_valid ? g_gas_sample.raw : 0;
		env.gas_valid = gas_valid ? 1 : 0;
		env.gas_digital = g_gas_sample.digital ? 1 : 0;
		env.buzzer = buzzer_on ? 1 : 0;
		env.alarm_state = alarm_state;
		env.valid = true;
		const int tx = g_tel.sendEnv(env, static_cast<uint32_t>(k_uptime_get()));
		if (tx != 0) {
			LOG_WRN_ONCE("env tx failed (%d)", tx);
		}
	}

	if (gpio_is_ready_dt(&kStatusLed)) {
		(void)gpio_pin_toggle_dt(&kStatusLed);
	}
}

/* 三键轮询：30ms 一次，连续两次同样电平才认；短按/长按分别处理 */
struct KeyState {
	const struct gpio_dt_spec *spec;
	bool last_pressed;
	uint8_t stable;
	int64_t press_start_ms;
	bool long_fired;
	bool armed; /* 上电时就按住的键，先松开一次才允许触发动作 */
};

void keyOnShort(uint8_t index)
{
	switch (index) {
	case 0:
		o431::ui::toggleTheme();
		break;
	case 1:
		if (g_manual_alarm_until_ms > k_uptime_get()) {
			g_manual_alarm_until_ms = 0;
			LOG_INF("KEY2: 手动报警取消");
		} else {
			g_manual_alarm_until_ms =
				k_uptime_get() + static_cast<int64_t>(kManualAlarmDefaultSec) * 1000;
			g_buzzer_mute_until_ms = 0;
			LOG_INF("KEY2: 手动报警 %u s", static_cast<unsigned>(kManualAlarmDefaultSec));
		}
		break;
	case 2: {
		static const uint8_t levels[] = {25, 50, 75, 95};
		constexpr size_t count = sizeof(levels) / sizeof(levels[0]);
		uint8_t next = levels[0];

		for (size_t i = 0; i < count; ++i) {
			if (g_brightness_percent == levels[i]) {
				next = levels[(i + 1) % count];
				break;
			}
		}
		g_display_on = true;
		setDisplayBrightness(next);
		LOG_INF("KEY3: 亮度 %u%%", static_cast<unsigned>(next));
		break;
	}
	default:
		break;
	}
}

void keyOnLong(uint8_t index)
{
	switch (index) {
	case 1:
		g_buzzer_mute_until_ms =
			k_uptime_get() + static_cast<int64_t>(kBuzzerMuteSec) * 1000;
		LOG_INF("KEY2: 蜂鸣器静音 %u s", static_cast<unsigned>(kBuzzerMuteSec));
		break;
	case 2:
		g_display_on = !g_display_on;
		(void)o431::st7789::defaultPanel().setBrightness(
			g_display_on ? g_brightness_percent : 0);
		LOG_INF("KEY3: 屏幕%s", g_display_on ? "点亮" : "熄灭");
		break;
	default:
		break;
	}
}

void keyTick(lv_timer_t *timer)
{
	ARG_UNUSED(timer);

	static KeyState keys[] = {
		{&kKey1, false, 0, 0, false, true},
		{&kKey2, false, 0, 0, false, true},
		{&kKey3, false, 0, 0, false, true},
	};
	constexpr size_t count = sizeof(keys) / sizeof(keys[0]);
	const int64_t now = k_uptime_get();

	// 首次轮询：记录上电时按键状态（PC13 在 RTC/LSE 域，上电可能误读按下）
	static bool initialized;

	if (!initialized) {
		initialized = true;

		for (size_t i = 0; i < count; ++i) {
			if (!gpio_is_ready_dt(keys[i].spec)) {
				continue;
			}

			const bool pressed = gpio_pin_get_dt(keys[i].spec) > 0;

			keys[i].last_pressed = pressed;
			keys[i].press_start_ms = now;
			keys[i].long_fired = pressed;
			keys[i].armed = !pressed;

			if (pressed) {
				LOG_WRN("KEY%u 上电时为按下状态，先松开后才会生效",
					static_cast<unsigned>(i + 1));
			}
		}
		return;
	}

	for (size_t i = 0; i < count; ++i) {
		if (!gpio_is_ready_dt(keys[i].spec)) {
			continue;
		}

		const bool pressed = gpio_pin_get_dt(keys[i].spec) > 0; /* ACTIVE_LOW */

		if (pressed == keys[i].last_pressed) {
			keys[i].stable = 0;
		} else if (++keys[i].stable >= 2) {
			keys[i].stable = 0;
			keys[i].last_pressed = pressed;

			if (pressed) {
				keys[i].press_start_ms = now;
				keys[i].long_fired = false;
			} else {
				if (keys[i].armed && !keys[i].long_fired) {
					keyOnShort(static_cast<uint8_t>(i));
				}
				keys[i].armed = true;
				keys[i].long_fired = false;
			}
		}

		if (keys[i].armed && keys[i].last_pressed && !keys[i].long_fired &&
		    now - keys[i].press_start_ms >= 1500) {
			keys[i].long_fired = true;
			keyOnLong(static_cast<uint8_t>(i));
		}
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

	/* 环境光 + 温湿度 + 气体 + 蜂鸣器 */
	initLight();
	initClimate();
	initGas();
	initBuzzer();

	if (o431::ws2812::init() != 0) {
		LOG_WRN("WS2812 status LED unavailable");
	}

	/* 板间遥测：对端（ESP32-CAM）不在线也只是发不出去，不影响本机功能 */
	if (g_tel.init() == 0) {
		g_tel_ready = true;
		LOG_INF("telemetry link ready: USART2 @ %u 8N1 -> ESP32-CAM",
			static_cast<unsigned>(o431::telemetry::kBaudrate));

		if (g_tel.startRx(handleCommand) == 0) {
			LOG_INF("USART2 downlink ready (ESP32 -> STM32 commands)");
		} else {
			LOG_WRN("USART2 downlink RX start failed, 下行指令不可用");
		}
	} else {
		LOG_WRN("telemetry link unavailable (USART2), 板间遥测关闭");
	}

	if (gpio_is_ready_dt(&kStatusLed)) {
		(void)gpio_pin_configure_dt(&kStatusLed, GPIO_OUTPUT_INACTIVE);
	}

	/* 扩展板 3 键：输入（内部上拉，低电平按下） */
	const struct gpio_dt_spec *const keys[] = {&kKey1, &kKey2, &kKey3};

	for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i) {
		if (gpio_is_ready_dt(keys[i])) {
			(void)gpio_pin_configure_dt(keys[i], GPIO_INPUT);
		} else {
			LOG_WRN("KEY%u gpio not ready", static_cast<unsigned>(i + 1));
		}
	}

	// LVGL 由 Zephyr SYS_INIT 初始化，display 没就绪会提前 return，此时调 lv_* 会踩 BUS FAULT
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
	o431::ui::setBodyThresholds(g_body_low_c, g_body_high_c);
	uiTick(nullptr);

	/* 热阵列交给独立线程，避免 1.5KB 帧读卡住界面 */
	k_thread_create(&g_mlx_thread_data, g_mlx_stack, K_THREAD_STACK_SIZEOF(g_mlx_stack),
			mlxSampleThread, nullptr, nullptr, nullptr, kSampleThreadPriority, 0,
			K_NO_WAIT);
	k_thread_name_set(&g_mlx_thread_data, "mlx90642");

	/* 温湿度同理：上游 fetch 阻塞 80ms，不能放 LVGL 定时器里 */
	k_thread_create(&g_climate_thread_data, g_climate_stack,
			K_THREAD_STACK_SIZEOF(g_climate_stack), climateSampleThread, nullptr,
			nullptr, nullptr, kSampleThreadPriority, 0, K_NO_WAIT);
	k_thread_name_set(&g_climate_thread_data, "aht20");

	lv_timer_create(uiTick, kUiPeriodMs, nullptr);
	lv_timer_create(keyTick, kKeyPollMs, nullptr);

	while (true) {
		lv_timer_handler();
		k_msleep(10);
	}

	return 0;
}
