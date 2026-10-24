/*
 * F407 -> ESP32 -> 后端 的遥测桥
 *
 * F407 通过 USART2 按统一帧格式（shared/telemetry/telemetry_frame.h）持续发送
 * 热成像帧（0x02）和环境帧（0x03）；本桥从 UART2 收字节流、按协议切帧、补上
 * 会话号后，原样用 WebSocket 转发到后端的 /api/telemetry/upload。
 *
 * 为什么走 ESP32 转发：F407 不联网，ESP32-CAM 是本地设备唯一的 WiFi 出口
 * （与相机 JPEG 帧共用同一条 WiFi，但用独立的 WebSocket 连接和独立端点）。
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef O431_UART_BRIDGE_H_
#define O431_UART_BRIDGE_H_

#ifdef __cplusplus
extern "C" {
#endif

/*
 * 启动遥测桥（只调用一次，WiFi 连上之后再调）。
 *
 * camera_ws_uri：相机通道的地址，用来推导遥测通道地址
 *                wss://host/api/camera/upload?token=x
 *            -> wss://host/api/telemetry/upload?token=x
 * 推导失败（地址格式不对）只打日志、不启动，不影响相机推流。
 */
void o431_bridge_start(const char *camera_ws_uri);

#ifdef __cplusplus
}
#endif

#endif /* O431_UART_BRIDGE_H_ */
