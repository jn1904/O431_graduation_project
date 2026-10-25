/*
 * MQTT 遥测 + 指令通道（esp-mqtt）
 *
 * 分工（按设计）：相机 JPEG 走 WebSocket（见 main.c / ws_client.c），
 * 其余数据与指令走 MQTT：
 *
 *   上行  <prefix>/<dev>/thermal   = 统一帧 0x02（1549 B，2.5Hz，QoS0）
 *   上行  <prefix>/<dev>/env       = 统一帧 0x03（25 B，2Hz，QoS1）
 *   状态  <prefix>/<dev>/status    = {"online":true/false}（retain=1；掉线用 LWT）
 *   回执  <prefix>/<dev>/ack       = 指令执行结果（JSON）
 *   下行  <prefix>/<dev>/cmd       = 指令（JSON：{"cmd":"reboot"} / {"cmd":"ping"}）
 *
 * <dev> = WiFi STA MAC 后 3 字节（6 位 hex），broker/前缀/账号来自配网页面。
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "config_store.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 启动 MQTT 客户端（WiFi 连上之后再调用；连不上会自己退避重连） */
void o431_mqtt_uplink_start(const o431_config_t *cfg);

/* 当前是否已连上 broker */
bool o431_mqtt_connected(void);

/*
 * 发布一帧统一帧：按 type 自动选 thermal / env 主题。
 * 返回 0 表示已提交给 esp-mqtt（未连接或主题不支持返回负值）。
 */
int o431_mqtt_publish_frame(uint8_t type, const uint8_t *frame, size_t len);

#ifdef __cplusplus
}
#endif
