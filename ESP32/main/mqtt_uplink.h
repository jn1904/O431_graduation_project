// MQTT 遥测 + 指令通道（esp-mqtt）
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "config_store.h"

#ifdef __cplusplus
extern "C" {
#endif

// 启动 MQTT 客户端（WiFi 连上后调用，失败自动重连）
void o431_mqtt_uplink_start(const o431_config_t *cfg);

// 当前是否已连上 broker
bool o431_mqtt_connected(void);

// 设备 ID：WiFi STA MAC 后 3 字节小写 hex
void o431_device_id(char out[8]);

// 按帧类型发布到 thermal / env 主题
int o431_mqtt_publish_frame(uint8_t type, const uint8_t *frame, size_t len);

// 把 STM32 的 ACK 转发到 MQTT ack 主题
void o431_mqtt_publish_stm32_ack(uint16_t seq, uint8_t opcode, uint8_t status,
                                 int32_t value0, int32_t value1);

#ifdef __cplusplus
}
#endif
