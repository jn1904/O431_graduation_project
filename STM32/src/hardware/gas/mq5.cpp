/*
 * MQ-5 驱动实现。电路、分压与 ppm 说明见 mq5.h。
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <mq5.h>

#include <math.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(o431_mq5, CONFIG_LOG_DEFAULT_LEVEL);

namespace o431::mq5 {

namespace {

/* ---- 载板电路常量（原理图 v1 SCH-06，1% 电阻）---- */
constexpr float kRlOhm = 20000.0f;  /* RL 负载电阻 */
constexpr float kVcVolt = 5.0f;     /* 传感器工作电压 */
constexpr float kDivider = 1.5f;    /* V_B = (R7+R8)/R8 × V_ADC = 1.5 */

/*
 * ---- ppm 估算 ----
 * MQ-5 数据手册的 LPG 灵敏度曲线在对数坐标上是直线：
 *   Rs/R0 = K × ppm^(-b)，b ≈ 0.45（斜率），R0 = 1000ppm LPG 下的 Rs。
 * 取锚点「1000ppm → Rs/R0 = 1」得 K = 1000^b ≈ 22.4。
 * R0 默认按设计注释（5000ppm 时 Rs 约 10~60kΩ）折中取 50kΩ；
 * 实机标定后改这里，或用万用表/标气反推。
 */
constexpr float kCurveK = 22.4f;
constexpr float kCurveB = 0.45f;
constexpr float kR0Ohm = 50000.0f;

constexpr float kPpmMax = 20000.0f;

/* 电压下限保护：V_B 太小时 Rs 趋于无穷（传感器未接/加热未开） */
constexpr float kMinVbVolt = 0.02f;

} /* namespace */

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

	ret = adc_read_dt(&spec_, &seq);
	if (ret != 0) {
		sample->valid = false;
		return ret;
	}

	int32_t mv = buf;

	ret = adc_raw_to_millivolts_dt(&spec_, &mv);
	if (ret != 0) {
		sample->valid = false;
		return ret;
	}

	sample->raw = static_cast<uint16_t>(buf);

	const float v_adc = static_cast<float>(mv) / 1000.0f;
	const float v_b = v_adc * kDivider;

	sample->v_b_volt = v_b;

	if (v_b < kMinVbVolt) {
		/* 传感器未接、加热丝断开或 SW3 没合：不给出浓度 */
		sample->rs_kohm = 0.0f;
		sample->ppm = 0.0f;
		sample->valid = false;
		return 0;
	}

	const float rs = kRlOhm * (kVcVolt - v_b) / v_b;
	const float ratio = rs / kR0Ohm;
	float ppm = 0.0f;

	if (ratio > 0.0f) {
		ppm = powf(kCurveK / ratio, 1.0f / kCurveB);
	}

	sample->rs_kohm = rs / 1000.0f;
	sample->ppm = CLAMP(ppm, 0.0f, kPpmMax);
	sample->valid = true;

	return 0;
}

Gas &defaultGas()
{
	static Gas gas;

	return gas;
}

} /* namespace o431::mq5 */
