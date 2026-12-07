// 环境监测仪表盘（LVGL 页面，版式配色 1:1 对应 doc/pic/index.html 的 320x240 设计稿）
// SPDX-License-Identifier: Apache-2.0

#ifndef O431_UI_DASHBOARD_H_
#define O431_UI_DASHBOARD_H_

#include <stdint.h>

#include <math.h>

namespace o431::ui {

// 页面数据源（NAN 表示该路无数据，页面显示 "----" / "无数据"）
struct EnvData {
	float temperature_c = NAN; // AHT20 气温
	float humidity_rh = NAN;   // AHT20 湿度
	float light_lx = NAN;      // AP3216C 照度
	float body_c = NAN;        // MLX90642 初检体温
	float gas_ppm = NAN;       // MQ-5 可燃气体（ppm 为未标定估算值）
	uint32_t uptime_s = 0;     // 开机计时（未对时时用作顶栏时钟）
	uint32_t clock_s = 0;      // 本地墙钟秒数（自 epoch）
	bool clock_valid = false;  // true = 用 clock_s 显示 HH:MM
	bool online = true;        // 设备在线
};

// 体温阈值（°C），同时用于屏幕判定和提示文案
void setBodyThresholds(float low_c, float high_c);
void setDarkTheme(bool dark);

// 建页面（LVGL 初始化完成、显示设备就绪后调用一次）
void createDashboard();

// 刷新数据（可从 LVGL 定时器里周期调用）
void updateDashboard(const EnvData &data);

// 请求切换浅色/深色主题（只置标志，重建在 UI 自己的 30ms 定时器里做）
void toggleTheme();

} // namespace o431::ui

#endif // O431_UI_DASHBOARD_H_
