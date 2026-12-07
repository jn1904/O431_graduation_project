// MQ-5 驱动实现（电路、分压与 ppm 说明见 mq5.h）
// SPDX-License-Identifier: Apache-2.0

#include <mq5.h>

#include <math.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(o431_mq5, CONFIG_LOG_DEFAULT_LEVEL);

namespace o431::mq5 {

namespace {

// 载板电路常量（原理图 v1 SCH-06，1% 电阻）
constexpr float kRlOhm = 20000.0f;  // RL 负载电阻
constexpr float kVcVolt = 5.0f;     // 传感器工作电压
constexpr float kDivider = 1.5f;    // V_B = (R7+R8)/R8 × V_ADC = 1.5

// ppm 幂律估算：Rs/R0 = K × ppm^(-b)，b≈0.45，R0 默认 50kΩ（实机标定后改这里）
constexpr float kCurveK = 22.4f;
constexpr float kCurveB = 0.45f;
constexpr float kR0Ohm = 50000.0f;

constexpr float kPpmMax = 20000.0f;

// 电压下限保护：V_B 太小时 Rs 趋于无穷（传感器未接/加热未开）
constexpr float kMinVbVolt = 0.02f;

// 每次 9 样本中值滤波，再做一阶低通（alpha=0.2，约 2.5s 时间常数）
constexpr int kOversample = 9;
constexpr float kEmaAlpha = 0.2f;

// DO 数字模式判定：滞回 + 去抖，只保留正常/报警两态
constexpr uint16_t kDoInitialThreshold = 1200;
constexpr uint16_t kDoHysteresisHigh = 1600;
constexpr uint16_t kDoHysteresisLow = 800;
constexpr uint8_t kDoDebounceSamples = 2;

// 样本很少，插入排序求中值
uint16_t medianOf(uint16_t *values, int count)
{
	for (int i = 1; i < count; ++i) {
		const uint16_t v = values[i];
		int j = i - 1;

		while (j >= 0 && values[j] > v) {
			values[j + 1] = values[j];
			--j;
		}
		values[j + 1] = v;
	}

	return values[count / 2];
}

} // namespace

int Gas::init()
{
	if (!adc_is_ready_dt(&spec_)) {
		LOG_ERR("adc not ready");
		return -ENODEV;
	}

	int ret = adc_channel_setup_dt(&spec_);

	if (ret != 0) {
		LOG_ERR("adc channel setup failed (%d)", ret);
		return ret;
	}

	LOG_INF("mq5 ready: %s channel %u", spec_.dev->name, spec_.channel_id);
	return 0;
}

void Gas::setInputMode(bool digital, bool active_low)
{
	digital_ = digital;
	active_low_ = active_low;
	ema_valid_ = false;
	do_initialized_ = false;
	do_stable_ = 0;
	LOG_INF("mq5 mode: %s, DO %s电平报警", digital ? "DO" : "AO",
		active_low ? "低" : "高");
}

// 采一次并换算成 Rs/ppm（或 DO 报警态）
int Gas::read(Sample *sample)
{
	int16_t buf = 0;
	struct adc_sequence seq = {
		.buffer = &buf,
		.buffer_size = sizeof(buf),
	};

	int ret = adc_sequence_init_dt(&spec_, &seq);

	if (ret != 0) {
		return ret;
	}

	uint16_t raw_values[kOversample];

	for (int i = 0; i < kOversample; ++i) {
		int16_t one = 0;

		seq.buffer = &one;
		seq.buffer_size = sizeof(one);
		ret = adc_read_dt(&spec_, &seq);
		if (ret != 0) {
			sample->valid = false;
			return ret;
		}
		raw_values[i] = static_cast<uint16_t>(one);
	}

	const uint16_t raw = medianOf(raw_values, kOversample);
	int32_t mv = raw;

	ret = adc_raw_to_millivolts_dt(&spec_, &mv);
	if (ret != 0) {
		sample->valid = false;
		return ret;
	}

	sample->raw = raw;

	const float v_adc = static_cast<float>(mv) / 1000.0f;
	const float v_b = v_adc * kDivider;

	sample->v_b_volt = v_b;

	if (digital_) {
		bool high;

		if (!do_initialized_) {
			high = raw >= kDoInitialThreshold;
			do_high_ = high;
			do_initialized_ = true;
			do_stable_ = 0;
		} else if (raw >= kDoHysteresisHigh) {
			high = true;
		} else if (raw <= kDoHysteresisLow) {
			high = false;
		} else {
			// 中间区保持上次状态，绝不进入「无数据」
			high = do_high_;
		}

		if (high != do_high_) {
			if (++do_stable_ >= kDoDebounceSamples) {
				do_high_ = high;
				do_stable_ = 0;
			}
		} else {
			do_stable_ = 0;
		}

		sample->digital = true;
		sample->rs_kohm = 0.0f;
		sample->ppm = 0.0f;
		sample->alarm = active_low_ ? !do_high_ : do_high_;
		sample->valid = true;
		return 0;
	}

	if (v_b < kMinVbVolt) {
		// 传感器未接、加热丝断开或分压开关未合：不给出浓度
		sample->rs_kohm = 0.0f;
		sample->ppm = 0.0f;
		sample->valid = false;
		ema_valid_ = false;
		return 0;
	}

	const float rs = kRlOhm * (kVcVolt - v_b) / v_b;
	const float ratio = rs / kR0Ohm;
	float ppm = 0.0f;

	if (ratio > 0.0f) {
		ppm = powf(kCurveK / ratio, 1.0f / kCurveB);
	}

	ppm = CLAMP(ppm, 0.0f, kPpmMax);

	if (!ema_valid_) {
		ema_ppm_ = ppm;
		ema_valid_ = true;
	} else {
		ema_ppm_ += kEmaAlpha * (ppm - ema_ppm_);
	}

	sample->rs_kohm = rs / 1000.0f;
	sample->ppm = CLAMP(ema_ppm_, 0.0f, kPpmMax);
	sample->valid = true;

	// 每 5 秒打一条原始值，接串口时可直接判断 PA1 是否稳定
	static int64_t last_log_ms;

	const int64_t now = k_uptime_get();

	if (now - last_log_ms >= 5000) {
		last_log_ms = now;
		LOG_INF("raw=%u mv=%d Vb=%dmV Rs=%uohm ppm=%u",
			raw, static_cast<int>(mv), static_cast<int>(v_b * 1000.0f + 0.5f),
			static_cast<unsigned>(rs + 0.5f),
			static_cast<unsigned>(sample->ppm + 0.5f));
	}

	return 0;
}

Gas &defaultGas()
{
	static Gas gas;

	return gas;
}

} // namespace o431::mq5
