// MQ-5 可燃气体传感器（模拟量，PA1=ADC1_IN1；载板 v1 未贴 LM393，无 DO 引出）
// SPDX-License-Identifier: Apache-2.0

#ifndef O431_MQ5_H_
#define O431_MQ5_H_

#include <stdint.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/adc.h>

namespace o431::mq5 {

// 一次采样结果
struct Sample {
	uint16_t raw = 0;      // ADC 原始值（12bit，0~4095）
	float v_b_volt = 0.0f; // 传感器 B 点电压（还原分压后，0~5V）
	float rs_kohm = 0.0f;  // 传感器电阻 Rs（kΩ）
	float ppm = 0.0f;      // 估算浓度（ppm，未标定，仅供界面/报警）
	bool valid = false;
	bool digital = false;  // DO 数字模式（模块 DO 接到 PA1 时的调试路径）
	bool alarm = false;
};

class Gas {
public:
	int init();

	// 采一次并换算；ADC 读失败或电压异常时 valid=false
	int read(Sample *sample);

	// 切换输入模式：false=模拟量 Rs/ppm，true=数字量 alarm（active_low 时低电平=报警）
	void setInputMode(bool digital, bool active_low);

private:
	const struct adc_dt_spec spec_ = ADC_DT_SPEC_GET(DT_PATH(zephyr_user));

	bool digital_ = false;
	bool active_low_ = true;

	// DO 去抖/滞回状态（只保留正常/报警两态）
	bool do_high_ = true;
	bool do_initialized_ = false;
	uint8_t do_stable_ = 0;

	// ppm 指数曲线会放大 ADC 噪声，显示前做一阶低通
	bool ema_valid_ = false;
	float ema_ppm_ = 0.0f;
};

// 全局单例（绑定 devicetree zephyr,user 的 io-channels）
Gas &defaultGas();

} // namespace o431::mq5

#endif // O431_MQ5_H_
