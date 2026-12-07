// 环境监测仪表盘实现（横屏 320x240，版式配色对应 doc/pic/index.html）
// SPDX-License-Identifier: Apache-2.0

#include <dashboard.h>

#include <stdio.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

extern "C" {
#include <lvgl.h>
}

LV_FONT_DECLARE(lv_font_cn_12);
LV_FONT_DECLARE(lv_font_cn_20);

LOG_MODULE_REGISTER(o431_ui, CONFIG_DISPLAY_LOG_LEVEL);

namespace o431::ui {
namespace {

/* ============================ 主题（浅色 / 深色，可运行时切换） ============================ */
// 屏右上角按钮和板载 KEY1(PA0) 都调 toggleTheme()：换调色板指针 → 整页重建
struct Palette {
	uint32_t screen_top;
	uint32_t screen_bottom;
	uint32_t text_primary;
	uint32_t text_soft;
	uint32_t text_brand;
	uint32_t text_muted;
	uint32_t text_faint;
	uint32_t text_dim;
	uint32_t mint;
	uint32_t cyan;
	uint32_t amber;
	uint32_t red;
	uint32_t card_top;
	uint32_t card_bottom;
	uint32_t card_border;
	uint32_t meter_track;
	uint8_t meter_track_opa;
	bool dark;
};

// 浅色：纯白平铺（16 位色深下渐变会出色带，层次靠 1px 描边）
constexpr Palette kLightPalette = {
	0xFFFFFF, 0xFFFFFF,                     /* 页面底色：纯白平铺（上=下，无渐变） */
	0x17232D, 0x2E4152, 0x15212B,           /* 主文字 / 时钟 / 品牌 */
	0x5F7488, 0x8AA0B0, 0xB4C3CD,           /* 标签 / 说明 / 无数据 */
	0x0FA98C, 0x1B87D6, 0xC9821A, 0xD63A43, /* 薄荷 / 青 / 琥珀 / 红 */
	0xFFFFFF, 0xFFFFFF, 0xE2EAF0,           /* 卡片底 / 卡片渐变(=同色) / 描边 */
	0x5F7488, 30,                           /* 进度条轨道色 + 不透明度 */
	false,
};

/* 深色：深青黑底 + 亮色文字（第一版的观感） */
constexpr Palette kDarkPalette = {
	0x0A1724, 0x050B12,
	0xFFFFFF, 0xE9F3F5, 0xF2FCFA,
	0xCBD9E3, 0x9CB0BE, 0xA8BAC6,
	0x68E6C4, 0x5BC8FF, 0xFFBD66, 0xFF6B75,
	0x1A2732, 0x0F1C29, 0x33484F,
	0xFFFFFF, 12,
	true,
};

const Palette *g_pal = &kLightPalette;

/* 最近一帧数据：重建页面后立刻回填，避免闪一下 "----" */
EnvData g_last;

/* 体温阈值：默认 36.0–37.2°C，可由 ESP32 下行指令修改（RAM 保存） */
float g_body_low_c = 36.0f;
float g_body_high_c = 37.2f;

// 主题切换请求标志，由 30ms 定时器应用；下行线程也会写，故用 volatile
volatile bool g_theme_pending;
volatile bool g_theme_target_dark;
lv_timer_t *g_theme_timer;

/* ============================ 版式（横屏 320x240，对应设计稿 .screen/.topbar/.top/.bottom） ============================ */
constexpr int32_t kW = 320;
constexpr int32_t kH = 240;
constexpr int32_t kPadX = 10;      /* 设计稿 padding: 9px 10px */
constexpr int32_t kPadTop = 9;
constexpr int32_t kTopbarH = 24;
constexpr int32_t kGap = 7;

constexpr int32_t kContentY = kPadTop + kTopbarH + kGap; /* 40 */
constexpr int32_t kTopRowH = 104;
constexpr int32_t kBottomRowH = 80;
constexpr int32_t kBottomY = kContentY + kTopRowH + kGap; /* 151 */

constexpr int32_t kTempW = 164;                   /* 上排左卡 */
constexpr int32_t kSideX = kPadX + kTempW + kGap; /* 181 */
constexpr int32_t kSideW = kW - kPadX - kSideX;   /* 129 */
constexpr int32_t kMiniH = 48;                    /* 湿度/光照各 48，中间 8 */
constexpr int32_t kMiniGap = 8;

constexpr int32_t kSparkW = 56;
constexpr int32_t kSparkH = 18;
constexpr size_t kHistN = 10;

/* ============================ 字体 ============================ */
const lv_font_t *const kFontTiny = &lv_font_montserrat_10; /* 品牌副标题 */
const lv_font_t *const kFontSmall = &lv_font_cn_12;        /* 中文标签/说明（含 ASCII） */
const lv_font_t *const kFontBig = &lv_font_montserrat_28;  /* 主温度数字 */
const lv_font_t *const kFontMid = &lv_font_montserrat_20;  /* 次级数字 */
const lv_font_t *const kFontState = &lv_font_cn_20;        /* 气体状态大字 */

/* ============================ 句柄 ============================ */
struct Widgets {
	lv_obj_t *content; /* 离线时整体降透明度（设计稿 .content{opacity:.52}） */

	lv_obj_t *clock;
	lv_obj_t *theme_btn;
	lv_obj_t *theme_label;
	lv_obj_t *online_pill;
	lv_obj_t *online_dot;
	lv_obj_t *online_text;

	lv_obj_t *temp_value;
	lv_obj_t *temp_unit;
	lv_obj_t *temp_pill;
	lv_obj_t *temp_pill_text;
	lv_obj_t *temp_range;
	lv_obj_t *spark;
	lv_point_precise_t spark_points[kHistN];

	lv_obj_t *hum_value;
	lv_obj_t *hum_unit;
	lv_obj_t *hum_fill;
	lv_obj_t *light_value;
	lv_obj_t *light_unit;
	lv_obj_t *light_fill;

	lv_obj_t *body_card;
	lv_obj_t *body_value;
	lv_obj_t *body_unit;
	lv_obj_t *body_pill;
	lv_obj_t *body_pill_text;
	lv_obj_t *body_note;

	lv_obj_t *gas_card;
	lv_obj_t *gas_icon;
	lv_obj_t *gas_state;
	lv_obj_t *gas_tag;
	lv_obj_t *gas_tag_text;
	lv_obj_t *gas_ppm;
	lv_obj_t *gas_dot;
	lv_obj_t *gas_foot;

	/* 页面内部状态 */
	float temp_min;
	float temp_max;
	float hist[kHistN];
	size_t hist_count;
} g;

/* ============================ 基础构件 ============================ */

/* 去掉主题样式、不可点不可滚的空对象 */
lv_obj_t *makeObj(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t bg,
		  lv_opa_t bg_opa, int32_t radius)
{
	lv_obj_t *obj = lv_obj_create(parent);

	lv_obj_remove_style_all(obj);
	lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_remove_flag(obj, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_set_pos(obj, x, y);
	lv_obj_set_size(obj, w, h);
	lv_obj_set_style_radius(obj, radius, 0);
	lv_obj_set_style_bg_color(obj, lv_color_hex(bg), 0);
	lv_obj_set_style_bg_opa(obj, bg_opa, 0);

	return obj;
}

/* 卡片：深色微渐变 + 1px 描边 + 12px 圆角（设计稿 .card） */
lv_obj_t *makeCard(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h)
{
	lv_obj_t *card = makeObj(parent, x, y, w, h, g_pal->card_top, LV_OPA_COVER, 12);

	lv_obj_set_style_bg_grad_color(card, lv_color_hex(g_pal->card_bottom), 0);
	lv_obj_set_style_bg_grad_dir(card, LV_GRAD_DIR_VER, 0);
	lv_obj_set_style_border_width(card, 1, 0);
	lv_obj_set_style_border_color(card, lv_color_hex(g_pal->card_border), 0);
	lv_obj_set_style_border_opa(card, LV_OPA_COVER, 0);
	lv_obj_set_style_pad_all(card, 0, 0); /* 内部全部用绝对坐标 */

	return card;
}

lv_obj_t *makeLabel(lv_obj_t *parent, const char *text, const lv_font_t *font, uint32_t color,
		    int32_t x, int32_t y)
{
	lv_obj_t *label = lv_label_create(parent);

	lv_label_set_text(label, text);
	lv_obj_set_style_text_font(label, font, 0);
	lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
	lv_obj_set_pos(label, x, y);

	return label;
}

/* 图标块：主色圆角小方块（设计稿的线性图标做了简化） */
lv_obj_t *makeIconTile(lv_obj_t *parent, uint32_t accent, int32_t x, int32_t y, int32_t size)
{
	lv_obj_t *tile = makeObj(parent, x, y, size, size, accent, 46, size / 3);

	lv_obj_set_style_border_width(tile, 1, 0);
	lv_obj_set_style_border_color(tile, lv_color_hex(accent), 0);
	lv_obj_set_style_border_opa(tile, 70, 0);
	makeObj(tile, size / 2 - 1, size / 2 - 1, 3, 3, accent, LV_OPA_COVER, 1);

	return tile;
}

/* 胶囊标签：宽度随文字自适应（LV_SIZE_CONTENT） */
lv_obj_t *makePill(lv_obj_t *parent, lv_obj_t **out_text, const char *text, uint32_t accent,
		   int32_t h)
{
	lv_obj_t *pill = makeObj(parent, 0, 0, 10, h, accent, 30, LV_RADIUS_CIRCLE);

	lv_obj_set_width(pill, LV_SIZE_CONTENT);
	lv_obj_set_style_pad_hor(pill, 6, 0);
	lv_obj_set_style_border_width(pill, 1, 0);
	lv_obj_set_style_border_color(pill, lv_color_hex(accent), 0);
	lv_obj_set_style_border_opa(pill, 60, 0);

	lv_obj_t *label = makeLabel(pill, text, kFontSmall, accent, 0, 0);

	lv_obj_center(label);
	*out_text = label;

	return pill;
}

/* 改胶囊配色（按状态切 mint/cyan/amber/red/faint） */
void setPill(lv_obj_t *pill, lv_obj_t *text, const char *label, uint32_t accent)
{
	lv_label_set_text(text, label);
	lv_obj_set_style_text_color(text, lv_color_hex(accent), 0);
	lv_obj_set_style_bg_color(pill, lv_color_hex(accent), 0);
	lv_obj_set_style_bg_opa(pill, 30, 0);
	lv_obj_set_style_border_color(pill, lv_color_hex(accent), 0);
	lv_obj_set_style_border_opa(pill, 60, 0);
}

/* 卡片底部 2px 进度条：返回需要改宽度的 fill */
lv_obj_t *makeMeter(lv_obj_t *card, uint32_t accent, int32_t card_w, int32_t card_h)
{
	makeObj(card, 1, card_h - 3, card_w - 2, 2, g_pal->meter_track,
		g_pal->meter_track_opa, 1); /* 轨道颜色随主题 */

	return makeObj(card, 1, card_h - 3, 0, 2, accent, LV_OPA_COVER, 1);
}

void setMeter(lv_obj_t *fill, int32_t full_w, float percent)
{
	if (percent < 0.0f) {
		percent = 0.0f;
	}
	if (percent > 100.0f) {
		percent = 100.0f;
	}
	lv_obj_set_width(fill, static_cast<int32_t>(static_cast<float>(full_w) * percent / 100.0f));
}

/* 浮点 -> 「整数.一位小数」，不依赖 LVGL 的浮点 printf */
void setTenths(lv_obj_t *label, float value)
{
	int32_t t10 = static_cast<int32_t>(value * 10.0f + (value >= 0.0f ? 0.5f : -0.5f));
	int32_t frac = t10 % 10;

	if (frac < 0) {
		frac = -frac;
	}
	lv_label_set_text_fmt(label, "%d.%d", static_cast<int>(t10 / 10), static_cast<int>(frac));
}

/* 单位紧跟在数字右下角 */
void alignUnit(lv_obj_t *unit, lv_obj_t *value)
{
	lv_obj_align_to(unit, value, LV_ALIGN_OUT_RIGHT_BOTTOM, 2, -2);
}

/* ============================ 主题切换 ============================ */
void applyThemeSwitch()
{
	g_pal = g_theme_target_dark ? &kDarkPalette : &kLightPalette;

	/* 整页重建：清掉旧页面 → 按新配色建一遍 → 回填最近一帧数据 */
	lv_obj_clean(lv_screen_active());
	createDashboard();
	updateDashboard(g_last);
}

void themeTimerCb(lv_timer_t *)
{
	if (!g_theme_pending) {
		return;
	}
	g_theme_pending = false;
	applyThemeSwitch();
}

/* 屏上按钮的事件回调：只置标志，实际重建交给 30ms 定时器 */
void onThemeButton(lv_event_t *event)
{
	if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
		toggleTheme();
	}
}

/* ============================ 顶栏 ============================ */
void createTopbar(lv_obj_t *screen)
{
	lv_obj_t *tile = makeObj(screen, kPadX, kPadTop + 1, 22, 22, g_pal->mint, 56, 8);

	lv_obj_set_style_border_width(tile, 1, 0);
	lv_obj_set_style_border_color(tile, lv_color_hex(g_pal->mint), 0);
	lv_obj_set_style_border_opa(tile, 72, 0);
	makeObj(tile, 8, 8, 6, 6, g_pal->mint, LV_OPA_COVER, 3); /* 简化版品牌图标 */

	makeLabel(screen, "环境监测", kFontSmall, g_pal->text_brand, kPadX + 28, kPadTop - 1);
	makeLabel(screen, "ENV MONITOR", kFontTiny, g_pal->text_faint, kPadX + 28, kPadTop + 12);

	/* 右上角：配色切换按钮（浅色 <-> 深色，和板载 KEY1 等价） */
	g.theme_btn = makeObj(screen, 0, kPadTop, 30, 22, g_pal->mint, 40, 7);
	lv_obj_align(g.theme_btn, LV_ALIGN_TOP_RIGHT, -kPadX, kPadTop);
	lv_obj_add_flag(g.theme_btn, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_set_style_border_width(g.theme_btn, 1, 0);
	lv_obj_set_style_border_color(g.theme_btn, lv_color_hex(g_pal->mint), 0);
	lv_obj_set_style_border_opa(g.theme_btn, 70, 0);
	lv_obj_set_style_bg_opa(g.theme_btn, 80, LV_PART_MAIN | LV_STATE_PRESSED);
	lv_obj_add_event_cb(g.theme_btn, onThemeButton, LV_EVENT_CLICKED, nullptr);
	/* 标签写「点下去会切到哪个主题」：当前浅色 -> 显示"黑"，当前深色 -> 显示"白" */
	g.theme_label =
		makeLabel(g.theme_btn, g_pal->dark ? "白" : "黑", kFontSmall, g_pal->mint, 0, 0);
	lv_obj_center(g.theme_label);

	/* 右侧：在线胶囊 + 时钟（排在按钮左边） */
	g.online_pill = makeObj(screen, 0, kPadTop + 1, 46, 17, g_pal->mint, 26, LV_RADIUS_CIRCLE);
	lv_obj_align_to(g.online_pill, g.theme_btn, LV_ALIGN_OUT_LEFT_TOP, -8, 2);
	lv_obj_set_style_border_width(g.online_pill, 1, 0);
	lv_obj_set_style_border_color(g.online_pill, lv_color_hex(g_pal->mint), 0);
	lv_obj_set_style_border_opa(g.online_pill, 36, 0);
	g.online_dot = makeObj(g.online_pill, 6, 6, 5, 5, g_pal->mint, LV_OPA_COVER, LV_RADIUS_CIRCLE);
	g.online_text = makeLabel(g.online_pill, "在线", kFontSmall, g_pal->text_primary, 14, 1);

	g.clock = makeLabel(screen, "00:00", kFontSmall, g_pal->text_soft, 0, kPadTop + 2);
	lv_obj_align_to(g.clock, g.online_pill, LV_ALIGN_OUT_LEFT_TOP, -8, 1);
}

/* ============================ 气温卡片（上排左，164x104） ============================ */
void createTempCard(lv_obj_t *parent)
{
	lv_obj_t *card = makeCard(parent, kPadX, kContentY, kTempW, kTopRowH);

	makeIconTile(card, g_pal->mint, 12, 10, 16);
	makeLabel(card, "气温", kFontSmall, g_pal->text_muted, 32, 9);

	g.temp_pill = makePill(card, &g.temp_pill_text, "舒适", g_pal->mint, 17);
	lv_obj_align(g.temp_pill, LV_ALIGN_TOP_RIGHT, -10, 8);

	g.temp_value = makeLabel(card, "----", kFontBig, g_pal->text_primary, 12, 34);
	g.temp_unit = makeLabel(card, "°C", kFontSmall, g_pal->text_primary, 0, 0);
	alignUnit(g.temp_unit, g.temp_value);

	g.temp_range = makeLabel(card, "今日 --.-°–--.-°", kFontSmall, g_pal->text_faint, 12, 78);

	/* 迷你趋势曲线（设计稿的 sparkline） */
	g.spark = lv_line_create(card);
	lv_obj_remove_style_all(g.spark);
	lv_obj_remove_flag(g.spark, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_set_pos(g.spark, kTempW - 12 - kSparkW, 74);
	lv_obj_set_size(g.spark, kSparkW, kSparkH);
	lv_obj_set_style_line_width(g.spark, 2, LV_PART_MAIN);
	lv_obj_set_style_line_color(g.spark, lv_color_hex(g_pal->mint), LV_PART_MAIN);
	lv_obj_set_style_line_rounded(g.spark, true, LV_PART_MAIN);

	for (size_t i = 0; i < kHistN; ++i) {
		g.spark_points[i].x = static_cast<lv_value_precise_t>(
			static_cast<int32_t>(i) * kSparkW / static_cast<int32_t>(kHistN - 1));
		g.spark_points[i].y = static_cast<lv_value_precise_t>(kSparkH / 2);
	}
	lv_line_set_points(g.spark, g.spark_points, kHistN);
}

/* ============================ 湿度 / 光照（右列竖排，129x48） ============================ */
void createMiniCard(lv_obj_t *parent, int32_t y, uint32_t accent, const char *title,
		    const char *unit, lv_obj_t **out_value, lv_obj_t **out_unit, lv_obj_t **out_fill)
{
	lv_obj_t *card = makeCard(parent, kSideX, y, kSideW, kMiniH);

	makeLabel(card, title, kFontSmall, g_pal->text_muted, 10, 5);
	makeIconTile(card, accent, kSideW - 24, 5, 14);

	*out_value = makeLabel(card, "----", kFontMid, g_pal->text_primary, 10, 20);
	*out_unit = makeLabel(card, unit, kFontSmall, g_pal->text_faint, 0, 0);
	alignUnit(*out_unit, *out_value);

	*out_fill = makeMeter(card, accent, kSideW, kMiniH);
}

/* ============================ 体温初检（下排左，164x80） ============================ */
void createBodyCard(lv_obj_t *parent)
{
	g.body_card = makeCard(parent, kPadX, kBottomY, kTempW, kBottomRowH);
	makeIconTile(g.body_card, g_pal->amber, 12, 10, 16);
	makeLabel(g.body_card, "体温初检", kFontSmall, g_pal->text_muted, 32, 9);

	g.body_pill = makePill(g.body_card, &g.body_pill_text, "正常", g_pal->mint, 17);
	lv_obj_align(g.body_pill, LV_ALIGN_TOP_RIGHT, -10, 8);

	g.body_value = makeLabel(g.body_card, "----", kFontMid, g_pal->text_primary, 12, 34);
	g.body_unit = makeLabel(g.body_card, "°C", kFontSmall, g_pal->text_primary, 0, 0);
	alignUnit(g.body_unit, g.body_value);

	g.body_note = makeLabel(g.body_card, "体温传感器无数据", kFontSmall, g_pal->text_faint, 12, 58);
}

/* ============================ 气体报警（下排右，129x80） ============================ */
void createGasCard(lv_obj_t *parent)
{
	g.gas_card = makeCard(parent, kSideX, kBottomY, kSideW, kBottomRowH);

	g.gas_icon = makeIconTile(g.gas_card, g_pal->mint, 10, 10, 16);
	makeLabel(g.gas_card, "气体报警", kFontSmall, g_pal->text_muted, 30, 9);

	g.gas_tag = makePill(g.gas_card, &g.gas_tag_text, "安全", g_pal->mint, 17);
	lv_obj_align(g.gas_tag, LV_ALIGN_TOP_RIGHT, -8, 8);

	g.gas_state = makeLabel(g.gas_card, "无数据", kFontState, g_pal->text_faint, 10, 34);
	g.gas_ppm = makeLabel(g.gas_card, "-- ppm", kFontSmall, g_pal->text_muted, 0, 38);
	lv_obj_align(g.gas_ppm, LV_ALIGN_TOP_RIGHT, -10, 38);

	g.gas_dot = makeObj(g.gas_card, 10, 60, 4, 4, g_pal->mint, LV_OPA_COVER, LV_RADIUS_CIRCLE);
	g.gas_foot = makeLabel(g.gas_card, "未接入传感器", kFontSmall, g_pal->text_faint, 18, 56);
}

/* ============================ 刷新逻辑 ============================ */

void updateOnline(bool online)
{
	lv_label_set_text(g.online_text, online ? "在线" : "离线");
	lv_obj_set_style_text_color(g.online_text, lv_color_hex(online ? g_pal->text_primary : g_pal->text_dim), 0);
	lv_obj_set_style_bg_color(g.online_dot, lv_color_hex(online ? g_pal->mint : g_pal->text_dim), 0);
	lv_obj_set_style_bg_color(g.online_pill, lv_color_hex(online ? g_pal->mint : g_pal->text_dim), 0);
	lv_obj_set_style_bg_opa(g.online_pill, online ? 26 : 10, 0);
	lv_obj_set_style_border_color(g.online_pill, lv_color_hex(online ? g_pal->mint : g_pal->text_dim), 0);
	lv_obj_set_style_opa(g.content, online ? LV_OPA_COVER : 133, 0); /* .content{opacity:.52} */
}

void updateTemp(float t)
{
	if (isnan(t)) {
		lv_label_set_text(g.temp_value, "----");
		setPill(g.temp_pill, g.temp_pill_text, "无数据", g_pal->text_dim);
		lv_obj_set_style_text_color(g.temp_unit, lv_color_hex(g_pal->text_dim), 0);
		lv_label_set_text(g.temp_range, "今日 --.-°–--.-°");
		return;
	}

	setTenths(g.temp_value, t);

	uint32_t accent = g_pal->mint;
	const char *state = "舒适";

	if (t < 18.0f) {
		accent = g_pal->cyan;
		state = "偏冷";
	} else if (t > 28.0f) {
		accent = g_pal->amber;
		state = "偏热";
	}
	setPill(g.temp_pill, g.temp_pill_text, state, accent);
	lv_obj_set_style_text_color(g.temp_unit, lv_color_hex(g_pal->text_primary), 0);

	if (isnan(g.temp_min) || t < g.temp_min) {
		g.temp_min = t;
	}
	if (isnan(g.temp_max) || t > g.temp_max) {
		g.temp_max = t;
	}

	int32_t lo10 = static_cast<int32_t>(g.temp_min * 10.0f + 0.5f);
	int32_t hi10 = static_cast<int32_t>(g.temp_max * 10.0f + 0.5f);

	lv_label_set_text_fmt(g.temp_range, "今日 %d.%d°–%d.%d°", static_cast<int>(lo10 / 10),
			      static_cast<int>(lo10 % 10), static_cast<int>(hi10 / 10),
			      static_cast<int>(hi10 % 10));
}

/* 迷你趋势曲线：保留最近 kHistN 个采样，按当前量程映射 */
void updateSpark(float t)
{
	if (!isnan(t)) {
		if (g.hist_count < kHistN) {
			g.hist[g.hist_count++] = t;
		} else {
			memmove(&g.hist[0], &g.hist[1], sizeof(g.hist[0]) * (kHistN - 1));
			g.hist[kHistN - 1] = t;
		}
	}

	if (g.hist_count < 2) {
		return;
	}

	float lo = g.hist[0];
	float hi = g.hist[0];

	for (size_t i = 1; i < g.hist_count; ++i) {
		if (g.hist[i] < lo) {
			lo = g.hist[i];
		}
		if (g.hist[i] > hi) {
			hi = g.hist[i];
		}
	}
	if (hi - lo < 0.4f) { /* 太平就撑开一点，避免画成一条直线 */
		float mid = (hi + lo) * 0.5f;

		lo = mid - 0.2f;
		hi = mid + 0.2f;
	}

	for (size_t i = 0; i < g.hist_count; ++i) {
		float norm = (g.hist[i] - lo) / (hi - lo); /* 0..1 */

		g.spark_points[i].x = static_cast<lv_value_precise_t>(
			static_cast<int32_t>(i) * kSparkW / static_cast<int32_t>(kHistN - 1));
		g.spark_points[i].y = static_cast<lv_value_precise_t>(
			static_cast<int32_t>((1.0f - norm) * (kSparkH - 3)) + 2);
	}
	lv_line_set_points(g.spark, g.spark_points, static_cast<uint32_t>(g.hist_count));
}

void updateHumidity(float rh)
{
	if (isnan(rh)) {
		lv_label_set_text(g.hum_value, "----");
		setMeter(g.hum_fill, kSideW - 2, 0.0f);
		return;
	}
	lv_label_set_text_fmt(g.hum_value, "%d", static_cast<int>(rh + 0.5f));
	setMeter(g.hum_fill, kSideW - 2, rh);
}

void updateLight(float lx)
{
	if (isnan(lx)) {
		lv_label_set_text(g.light_value, "----");
		setMeter(g.light_fill, kSideW - 2, 0.0f);
		return;
	}
	lv_label_set_text_fmt(g.light_value, "%d", static_cast<int>(lx + 0.5f));
	/* 设计稿：326lx -> 32.6% 条长，即满量程 1000lx */
	setMeter(g.light_fill, kSideW - 2, lx / 10.0f);
}

void updateBody(float body)
{
	if (isnan(body)) {
		lv_label_set_text(g.body_value, "----");
		lv_obj_set_style_text_color(g.body_value, lv_color_hex(g_pal->text_dim), 0);
		lv_obj_set_style_text_color(g.body_unit, lv_color_hex(g_pal->text_dim), 0);
		setPill(g.body_pill, g.body_pill_text, "无数据", g_pal->text_dim);
		lv_label_set_text(g.body_note, "体温传感器无数据");
		return;
	}

	setTenths(g.body_value, body);

	char note[64];
	const int lo10 = static_cast<int>(g_body_low_c * 10.0f + 0.5f);
	const int hi10 = static_cast<int>(g_body_high_c * 10.0f + 0.5f);
	const char *prefix = "初筛通过";

	lv_obj_set_style_text_color(g.body_value, lv_color_hex(g_pal->text_primary), 0);
	lv_obj_set_style_text_color(g.body_unit, lv_color_hex(g_pal->text_primary), 0);

	if (body > g_body_high_c) {
		setPill(g.body_pill, g.body_pill_text, "偏高", g_pal->amber);
		prefix = "建议复测";
	} else if (body < g_body_low_c) {
		setPill(g.body_pill, g.body_pill_text, "偏低", g_pal->cyan);
		prefix = "注意保暖";
	} else {
		setPill(g.body_pill, g.body_pill_text, "正常", g_pal->mint);
	}

	snprintf(note, sizeof(note), "%s · 参考 %d.%d–%d.%d°C", prefix, lo10 / 10,
		 lo10 % 10, hi10 / 10, hi10 % 10);
	lv_label_set_text(g.body_note, note);
}

void updateGas(float ppm)
{
	uint32_t accent = g_pal->text_dim;
	const char *state = "无数据";
	const char *tag = "无数据";
	const char *foot = "未接入传感器";
	char ppm_text[16] = "-- ppm";

	if (!isnan(ppm)) {
		snprintf(ppm_text, sizeof(ppm_text), "%d ppm", static_cast<int>(ppm + 0.5f));

		if (ppm >= 200.0f) {
			accent = g_pal->red;
			state = "报警";
			tag = "危险";
			foot = "立即通风并撤离";
		} else if (ppm >= 50.0f) {
			accent = g_pal->amber;
			state = "注意";
			tag = "预警";
			foot = "浓度偏高，请通风";
		} else {
			accent = g_pal->mint;
			state = "正常";
			tag = "安全";
			foot = "无泄漏";
		}
	}

	lv_label_set_text(g.gas_state, state);
	lv_obj_set_style_text_color(g.gas_state, lv_color_hex(isnan(ppm) ? g_pal->text_dim : g_pal->text_primary), 0);
	setPill(g.gas_tag, g.gas_tag_text, tag, accent);
	lv_obj_set_style_bg_color(g.gas_dot, lv_color_hex(accent), 0);
	lv_label_set_text(g.gas_foot, foot);
	lv_label_set_text(g.gas_ppm, ppm_text);

	/* 图标块与卡片描边跟随状态色（设计稿 gas-card 的 --state-color/-border） */
	lv_obj_set_style_bg_color(g.gas_icon, lv_color_hex(accent), 0);
	lv_obj_set_style_border_color(g.gas_icon, lv_color_hex(accent), 0);
	lv_obj_t *dot = lv_obj_get_child(g.gas_icon, 0);

	if (dot != nullptr) {
		lv_obj_set_style_bg_color(dot, lv_color_hex(accent), 0);
	}
	lv_obj_set_style_border_color(g.gas_card, lv_color_hex(accent), 0);
	lv_obj_set_style_border_opa(g.gas_card, 90, 0);
}

} /* namespace */

void createDashboard()
{
	lv_obj_t *screen = lv_screen_active();

	/* 先确认 LVGL 显示尺寸和版式一致（竖屏/横屏配错时第一时间能在日志里看到） */
	lv_display_t *disp = lv_display_get_default();

	if (disp != nullptr) {
		int32_t w = lv_display_get_horizontal_resolution(disp);
		int32_t h = lv_display_get_vertical_resolution(disp);

		if (w != kW || h != kH) {
			LOG_WRN("display is %dx%d but page is laid out for %dx%d "
				"(check st7789v width/height/mdac)",
				static_cast<int>(w), static_cast<int>(h), static_cast<int>(kW),
				static_cast<int>(kH));
		}
	}

	/* 屏幕底色：深青黑 + 自上而下渐变（设计稿 145deg 渐变的横屏近似） */
	lv_obj_remove_flag(screen, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_set_style_bg_color(screen, lv_color_hex(g_pal->screen_top), 0);
	lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
	lv_obj_set_style_bg_grad_color(screen, lv_color_hex(g_pal->screen_bottom), 0);
	lv_obj_set_style_bg_grad_dir(screen, LV_GRAD_DIR_VER, 0);
	lv_obj_set_style_pad_all(screen, 0, 0);

	memset(&g, 0, sizeof(g));
	g.temp_min = NAN;
	g.temp_max = NAN;

	createTopbar(screen);

	/* 内容容器：离线时整体调透明度，顶栏不参与 */
	g.content = makeObj(screen, 0, 0, kW, kH, 0x000000, LV_OPA_TRANSP, 0);

	createTempCard(g.content);
	createMiniCard(g.content, kContentY, g_pal->cyan, "湿度", "%RH", &g.hum_value, &g.hum_unit,
		       &g.hum_fill);
	createMiniCard(g.content, kContentY + kMiniH + kMiniGap, g_pal->amber, "光照", "lx",
		       &g.light_value, &g.light_unit, &g.light_fill);
	createBodyCard(g.content);
	createGasCard(g.content);

	/* 主题切换定时器全局只需要一个：重建页面时不要重复创建 */
	if (g_theme_timer == nullptr) {
		g_theme_timer = lv_timer_create(themeTimerCb, 30, nullptr);
	}
}

void updateDashboard(const EnvData &data)
{
	g_last = data;

	const uint32_t clock_s = data.clock_valid ? data.clock_s : data.uptime_s;

	lv_label_set_text_fmt(g.clock, "%u:%02u",
			      static_cast<unsigned>((clock_s / 3600U) % 24U),
			      static_cast<unsigned>((clock_s / 60U) % 60U));

	updateOnline(data.online);
	updateTemp(data.temperature_c);
	updateSpark(data.temperature_c);
	updateHumidity(data.humidity_rh);
	updateLight(data.light_lx);
	updateBody(data.body_c);
	updateGas(data.gas_ppm);

	/* 数字宽度会变，单位重新贴一次 */
	alignUnit(g.temp_unit, g.temp_value);
	alignUnit(g.hum_unit, g.hum_value);
	alignUnit(g.light_unit, g.light_value);
	alignUnit(g.body_unit, g.body_value);
}

void toggleTheme()
{
	/* 只置标志：调用方可能是按键轮询或 LVGL 事件回调，不能在这里删对象 */
	g_theme_target_dark = g_theme_pending ? !g_theme_target_dark : !g_pal->dark;
	g_theme_pending = true;
}

void setDarkTheme(bool dark)
{
	/* 只置标志，不在这里读/改 LVGL 对象；本函数可能从下行 RX 线程调用 */
	g_theme_target_dark = dark;
	g_theme_pending = true;
}

void setBodyThresholds(float low_c, float high_c)
{
	if (low_c < 30.0f || high_c > 45.0f || low_c >= high_c) {
		return;
	}

	g_body_low_c = low_c;
	g_body_high_c = high_c;

	// 不在这里碰 LVGL：uiTick 每 500ms 调 updateDashboard()，updateBody() 会用新阈值刷新
}

} /* namespace o431::ui */
