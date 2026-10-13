/*
 * SoftAP + 网页配网（captive portal）
 *
 * 手机连上设备自己开的热点后，浏览器会自动弹出（或手动访问
 * http://192.168.4.1）一个配置页面，可以填 WiFi 名称/密码和后端地址，
 * 保存进 NVS 后自动重启进入正常推流模式。
 *
 * 不需要装任何 App，也不需要串口。
 */
#pragma once

/*
 * 进入配网模式。
 *
 * 这个函数不返回：配置保存成功会重启进正常推流模式；一直没人连接热点、
 * 空闲超过 PROV_IDLE_MS 也会重启一次（没配过网就再次进配网，配过网但
 * 连不上路由器就再去连一次）。
 *
 * 调用前必须已经完成：nvs_flash_init()、esp_netif_init()、
 * esp_event_loop_create_default()、esp_wifi_init()。
 */
void prov_run(void) __attribute__((noreturn));
