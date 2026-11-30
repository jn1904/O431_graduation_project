/*
 * MQ-5 可燃气体传感器（模拟量，载板原理图 v1 · SCH-06）
 *
 * 信号链（引脚见 doc/STM32F407引脚分配.md §2.8）：
 *   MQ-5 B 点 → RL = 20kΩ 对地 → R7/R8 = 10k/20k 分压 → PA1（ADC1_IN1，12bit）
 *     V_ADC = V_B × R8/(R7+R8) = 2/3 · V_B  →  V_B = 1.5 × V_ADC
 *     （原理图设计说明里写「V_B = 3 × V_ADC」与 10k/20k 的实际分压不符，
 *      这里按电路取 1.5；若实物是 20k/10k 反过来，改 mq5.cpp 的 kDivider）
 *     Rs  = RL × (Vc − V_B) / V_B，Vc = 5V（加热与桥压同轨），RL = 20kΩ
 *     浓度升高 → Rs 下降 → V_B 上升 → ADC 读数上升
 *
 * 载板 v1 **未贴** LM393 比较器（DNP），PA2/GAS_DO 没有引出，
 * 所以本驱动只做 ADC 采样；若要 DO，可按设计说明补贴 U5/RV1/R20/R21/C12。
 *
 * 关于 ppm：MQ 系列是电阻型传感器，浓度由 Rs/R0 的幂律曲线估算，
 * R0 必须实机标定（洁净空气或标气）。这里的曲线常数是数据手册量级的
 * **默认估算值**，用于让界面/报警阈值有量纲，不代表计量精度。
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef O431_MQ5_H_
#define O431_MQ5_H_

#include <stdint.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/adc.h>

namespace o431::mq5 {

/* 一次采样的结果 */
struct Sample {
	uint16_t raw = 0;      /* ADC 原始值（12bit，0~4095） */
	float v_b_volt = 0.0f; /* 传感器 B 点电压（还原分压后，0~5V） */
	float rs_kohm = 0.0f;  /* 传感器电阻 Rs（kΩ） */
	float ppm = 0.0f;      /* 估算浓度（ppm，未标定，仅供界面/报警） */
	bool valid = false;
};

class Gas {
public:
	int init();

	/* 采一次并换算；ADC 读失败或电压异常时 valid = false */
	int read(Sample *sample);

private:
	const struct adc_dt_spec spec_ = ADC_DT_SPEC_GET(DT_PATH(zephyr_user));
};

/* 全局单例（绑定 devicetree zephyr,user 的 io-channels） */
Gas &defaultGas();

} /* namespace o431::mq5 */

#endif /* O431_MQ5_H_ */
