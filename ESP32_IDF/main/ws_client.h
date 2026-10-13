/*
 * 极简 WebSocket 客户端（只用到 ESP32-CAM 上传所需的功能）
 *
 * 支持：ws:// 和 wss://（wss 用 esp_tls + 证书包）
 * 功能：握手、发送二进制帧（客户端掩码）、连接状态、关闭
 *
 * 不依赖 esp_websocket_client 托管组件，可离线编译。
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

typedef struct ws_client ws_client_t;

/** 连接并完成 WebSocket 握手；失败返回 NULL。timeout_ms 用于 TCP/TLS 建连和读写超时。 */
ws_client_t *ws_connect(const char *uri, int timeout_ms);

/** 发送一个二进制帧（自动分片不需要，调用方保证 len 合理）；成功返回 0。 */
int ws_send_bin(ws_client_t *client, const void *data, size_t len);

bool ws_is_connected(ws_client_t *client);

void ws_close(ws_client_t *client);
