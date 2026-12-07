// F407 -> ESP32 -> 后端 的 UART2 遥测桥（统一帧 -> MQTT）
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// 时区偏移（分钟）：中国标准时间
#define O431_TZ_OFFSET_MIN 480

// 启动遥测桥任务（WiFi 连上后调用）
void o431_bridge_start(void);

// 向 STM32 发下行指令（统一帧 0x04），返回序号
int o431_bridge_send_cmd(uint8_t opcode, int32_t arg0, int32_t arg1);

// 把已同步的 NTP 时间发给 STM32 校时
bool o431_bridge_send_time(void);

#ifdef __cplusplus
}
#endif
