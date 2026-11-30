/*
 * 环境监测仪表盘（LVGL 页面）
 *
 * 版式与配色 1:1 对应 doc/pic/index.html（320x240 横屏设计稿）：
 *   - 深青黑底 + 自上而下渐变，卡片式分区（圆角/细描边/微渐变）
 *   - 薄荷绿 #68E6C4 / 青 #5BC8FF / 琥珀 #FFBD66 / 红 #FF6B75 四色点缀
 *   - 胶囊状态标签、卡片底部 2px 进度条、大号数字 + 小单位
 *   - 顶栏：品牌图标 + 标题/副标题、时钟、在线状态
 *   - 上排：气温卡（左）+ 湿度/光照竖排（右）；下排：体温初检（左）+ 气体报警（右）
 *
 * 数据由 main.cpp 从各传感器填进 EnvData，用 NAN 表示该路无数据，
 * 页面会自动显示 "----" / "无数据" 并切到 muted 配色。
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef O431_UI_DASHBOARD_H_
#define O431_UI_DASHBOARD_H_

#include <stdint.h>

#include <math.h>

namespace o431::ui {

/* 页面数据源 */
struct EnvData {
	float temperature_c = NAN; /* AHT20 气温 */
	float humidity_rh = NAN;   /* AHT20 湿度 */
	float light_lx = NAN;      /* AP3216C 照度 */
	float body_c = NAN;        /* MLX90642 初检体温 */
	float gas_ppm = NAN;       /* MQ-5 可燃气体（PA1 ADC，ppm 为未标定估算值） */
	uint32_t uptime_s = 0;     /* 顶栏时钟（暂用开机计时，后期换 RTC/网络时间） */
	bool online = true;        /* 设备在线（后期接 ESP32-CAM 链路状态） */
};

/* 建页面（在 LVGL 初始化完成、显示设备就绪之后调用一次） */
void createDashboard();

/* 刷新数据（可从 LVGL 定时器里周期调用） */
void updateDashboard(const EnvData &data);

/*
 * 请求切换浅色/深色主题。只置标志，真正的重建在 UI 自己的 30ms 定时器里做，
 * 这样从按键 ISR/轮询、或屏上按钮的事件回调里调用都安全。
 */
void toggleTheme();

} /* namespace o431::ui */

#endif /* O431_UI_DASHBOARD_H_ */
