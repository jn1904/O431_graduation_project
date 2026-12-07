// SoftAP + 网页配网（captive portal），不依赖 App 与串口
#pragma once

// 进入配网模式（不返回）；保存成功或空闲超时都会重启
void prov_run(void) __attribute__((noreturn));
