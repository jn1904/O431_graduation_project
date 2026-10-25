/*
 * F407 -> ESP32 -> 后端 的遥测桥
 *
 * F407 通过 USART2 按统一帧格式（shared/telemetry/telemetry_frame.h）持续发送
 * 热成像帧（0x02）和环境帧（0x03）；本桥从 UART2 收字节流、按协议切帧、补上
 * 会话号，再按帧类型发布到 MQTT（见 mqtt_uplink.c）。
 *
 * 相机 JPEG 不走这里 —— 那条链路仍是 WebSocket（main.c / ws_client.c）。
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* 启动遥测桥任务（WiFi 连上、MQTT 客户端启动之后调用一次） */
void o431_bridge_start(void);

#ifdef __cplusplus
}
#endif
