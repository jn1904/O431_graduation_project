// 极简 WebSocket 客户端（ws:// 与 wss://，仅上传所需功能）
#pragma once

#include <stdbool.h>
#include <stddef.h>

typedef struct ws_client ws_client_t;

// 连接并完成 WebSocket 握手；失败返回 NULL
ws_client_t *ws_connect(const char *uri, int timeout_ms);

// 发送一个二进制帧；成功返回 0
int ws_send_bin(ws_client_t *client, const void *data, size_t len);

bool ws_is_connected(ws_client_t *client);

void ws_close(ws_client_t *client);
