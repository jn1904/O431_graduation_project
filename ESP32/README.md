# O431 ESP32-CAM 固件（相机推流 + MQTT 遥测/指令）

Ai-Thinker ESP32-CAM（经典 ESP32 + OV2640）：**相机 JPEG 走 WebSocket 推流，
热成像 / 环境数据与指令走 MQTT**，同时承担「本地设备唯一 WiFi 出口」的角色。

> 这是 **ESP-IDF v6.1** 工程，不是 Zephyr。原因见文末「为什么不用 Zephyr」。
> v6.1 里 MQTT 已从核心组件移到组件管理器，故 `main/idf_component.yml` 显式声明
> `espressif/mqtt`。

---

## 通道分工

| 数据 | 通道 | 代码 |
|---|---|---|
| 相机 JPEG（逐帧，~20 KB） | **WebSocket** `<后端>/api/camera/upload?token=` | `ws_client.c` + `main.c` |
| 热成像 / 环境（统一帧） | **MQTT** `<prefix>/<dev>/thermal|env` | `uart_bridge.c` → `mqtt_uplink.c` |
| 设备状态（在线 / 掉线） | **MQTT** `<prefix>/<dev>/status`（retain + LWT） | `mqtt_uplink.c` |
| 指令 / 回执 | **MQTT** `cmd` / `ack` | `mqtt_uplink.c` |

主题、QoS、负载格式和 broker 部署见 [`doc/MQTT通道.md`](../doc/MQTT通道.md)。

## 功能

- **网页配网**：固件不硬编码任何 Wi-Fi / 服务器地址。首次上电开热点
  `O431-CAM-xxxx`，手机连上 `http://192.168.4.1` 填：
  - WiFi 名称 / 密码；
  - 相机 WebSocket 地址（`ws://` 或 `wss://`）；
  - **MQTT 服务器 / 端口 / 用户名 / 密码 / 主题前缀**。

  保存进 NVS 后重启推流。想再改配置：**快速连续上电 3 次**重新进配网。
- **相机推流**：抓帧与发送两个任务，深度 1 队列丢旧留新，带自适应码率
  （`TARGET_BPS` 目标带宽），断线退避 1/2/4/8/16 s 重连。
- **遥测桥**：UART2（GPIO13 RX / GPIO14 TX，460800 8N1）收 F407 统一帧，
  切帧 → 补会话号 → 校验和差分更新 → 按类型发布到 MQTT。
- **指令**：订阅 `cmd`，本地处理 `reboot` / `ping`；其余转发给 STM32：
  - `{"cmd":"body_threshold","lowC":36.0,"highC":37.2}` → 体温阈值
  - `{"cmd":"manual_alarm","on":true,"seconds":10}` → STM32 蜂鸣器
  - `{"cmd":"set_brightness","value":60}` / `{"cmd":"set_theme","theme":"dark"}`
  - `{"cmd":"buzzer_test","seconds":3}` / `{"cmd":"query_settings"}`
  - `{"cmd":"apply_settings", ...}` → 后端保存设置/上线补发（阈值+亮度+主题）
  - STM32 执行后回 ACK，ESP32 转成 MQTT `ack`；转发失败时本地回 `{"ok":false}`。
- **校时**：优先 NTP（SNTP）；NTP 失败（部分热点封 UDP 123）时用
  `http://www.baidu.com/` 的 `Date` 响应头兜底（plain HTTP，避免 TLS 依赖正确时间）。
  时间有效后通过 UART2 发 `SET_TIME`（UTC epoch + 时区，默认 +480），之后每 10 分钟一次；
  检测到 F407 重启（时间戳回跳）时立即补发。
- **日志统计**：每 5 秒一行 `遥测: 收 N 帧 / MQTT 发 M / 重同步 R / 失败 F，MQTT 在线|断开`。

## 目录

```
ESP32/
├── CMakeLists.txt
├── sdkconfig.defaults        # 240 MHz + PSRAM + TLS / 上行吞吐等
├── partitions.csv
├── dependencies.lock         # esp32-camera / esp_jpeg / espressif-mqtt 版本锁定
├── components/dns_server/    # captive portal 的 DNS 重定向
├── main/
│   ├── CMakeLists.txt        # SRCS + INCLUDE_DIRS(../../shared/telemetry) + EMBED_FILES
│   ├── idf_component.yml     # espressif/esp32-camera + espressif/mqtt
│   ├── main.c                # 启动流程 / 相机 / 抓帧与发送任务
│   ├── config_store.{c,h}    # NVS：WiFi、相机 WS 地址、MQTT 五项、上电计数
│   ├── prov.{c,h}            # SoftAP + DNS + HTTP 配网服务
│   ├── prov_page.html        # 配网页面（EMBED_FILES 嵌进固件）
│   ├── ws_client.{c,h}       # 极简 WebSocket 客户端（ws / wss）
│   ├── uart_bridge.{c,h}     # UART2 收帧 → MQTT 发布
│   └── mqtt_uplink.{c,h}     # esp-mqtt 客户端：上行 + 指令
└── README.md
```

## 遥测桥（F407 → MQTT）

F407 通过 USART2 持续发两类二进制帧（格式见
[`shared/telemetry/telemetry_frame.h`](../shared/telemetry/telemetry_frame.h)）：

| 类型 | 负载 | 周期 | 后端子主题 |
|---|---|---|---|
| `0x02` 热成像 | 32×24 个 int16（大端，0.01 °C，无效 `0xCAA6`）= 1536 B | ~400-500 ms | `thermal`（QoS0） |
| `0x03` 环境 | 温湿度 / 气体 / 蜂鸣器 = 12 B | ~500 ms | `env`（QoS1） |

接线（460800 8N1，必须共地）：

| F407 | ESP32-CAM |
|---|---|
| PD5（USART2_TX） | **GPIO13**（UART2 RX） |
| PD6（USART2_RX） | **GPIO14**（UART2 TX，下行指令/校时必需） |
| GND | GND |

> **别接 UART0（GPIO1/3）**：那是烧录 + 串口日志口。烧录时把 PD5/PD6 拔掉或给 F407 断电。

桥的行为：

- 用 `o431_frame_scan()` 边收边切帧，长度/校验和不对丢 1 字节重新同步；
- **会话号由 ESP32 维护**：F407 时间戳回跳（≈ 它重启过）就自增，并差分更新
  校验和后写回帧头；
- MQTT 未连接或发送队列满时直接丢帧（热成像可丢，不排队）；
- 相机推流与 MQTT 完全独立，任一路断了不影响另一路。

## 配网流程

```
上电
 ├─ 快速连续上电 3 次          → 强制进配网
 ├─ NVS 里没有 Wi-Fi          → 进配网
 └─ 有配置 → 连接（3 次 × 15 秒）
      ├─ 成功 → 等 NTP 对时（仅 wss 需要）→ 相机 WS 推流 + MQTT 连接
      └─ 全失败 → 进配网

配网模式：热点 O431-CAM-<MAC后4位>（开放），页面 http://192.168.4.1
          可配 WiFi、相机 WebSocket 地址、MQTT 服务器/端口/账号/主题前缀
          只要还有手机连着热点就不会超时；空闲 10 分钟无人连接才重启重试
```

## 构建 / 烧录

需要 **ESP-IDF v6.1**（`espressif-env.sh` 已在仓库根目录）：

```bash
source ./espidf-env.sh
cd ESP32
idf.py set-target esp32
idf.py build
idf.py -p /dev/ttyUSB0 flash monitor
```

组件依赖由 `main/idf_component.yml` 声明，首次构建自动下载：
`espressif/esp32-camera ^2.0.4`、`espressif/mqtt ^1.1.0`（`esp_jpeg` 随前者引入）。

AI-Thinker ESP32-CAM 没有板载 USB，用 **USB-TTL**：

| USB-TTL | ESP32-CAM |
|---|---|
| 5V | 5V |
| GND | GND |
| TX | U0R（GPIO3） |
| RX | U0T（GPIO1） |

下载模式：**GPIO0 接 GND**，按一下 RST，然后烧录；烧完断开 GPIO0 再复位。

## 启动日志示例

```
I (xxxx) o431_cam: Got IP: 192.168.x.x
I (xxxx) o431_cfg: 配置已加载: SSID="..." camera=wss://... mqtt=192.168.74.201:1884/o431
I (xxxx) o431_mqtt: MQTT 上行已启动: mqtt://192.168.74.201:1884 | 主题 o431/
I (xxxx) o431_mqtt: 已连接 broker，订阅 o431/3f2a1c/cmd
I (xxxx) o431_bridge: 遥测桥已启动: UART2 RX=GPIO13 TX=GPIO14 @460800 8N1 -> MQTT
I (xxxx) o431_bridge: 遥测: 收 10 帧 / MQTT 发 10 / 重同步 0 / 失败 0，MQTT 在线
```

## 常用调整

| 想改 | 位置 |
|---|---|
| 相机分辨率 / JPEG 质量 / 目标码率 | `main/main.c`（`CAM_PIN_*`、`TARGET_BPS`、`FPS_MAX/MIN`） |
| 板间 UART 引脚 / 波特率 | `main/uart_bridge.c`（`BRIDGE_PIN_*`、`BRIDGE_BAUD`） |
| NTP / HTTP 校时 | `main/main.c` 的 `sync_time()` / `http_time_sync()` |
| 下发时区 | `main/uart_bridge.h` 的 `O431_TZ_OFFSET_MIN` |
| MQTT 默认 broker / 前缀 | `main/config_store.h`（`O431_DEFAULT_MQTT_*`），或配网页 |
| 默认相机 WebSocket 地址 | `main/config_store.h`（`O431_DEFAULT_WS_URI`） |
| 配网页面字段 | `main/prov_page.html` + `main/prov.c`（`h_cfg` / `h_save`） |
| 分区 / PSRAM / CPU | `partitions.csv`、`sdkconfig.defaults` |

## 已知限制

- **正常模式没有 HTTP 服务**：只在配网模式（AP + 80 端口）提供网页；
  实时画面由后端 `/api/camera/live` 提供给浏览器，设备本身不再暴露 `/`、`/jpg`；
- 相机参数是 `main.c` 里的常量（没有 `CAM_FRAME_SIZE` 这类宏）；
- 遥测数据在 MQTT 上**不落盘**：F407 重启前后靠会话号区分，历史回放还没有；
- 下行指令已覆盖阈值/报警/亮度/主题/校时；采样周期（`set_rate`）尚未实现；
- 时区固定 **UTC+8**（`uart_bridge.h` 的 `O431_TZ_OFFSET_MIN`），换地区需改宏；
- 固件与 IDF 版本绑定较紧（`espressif/mqtt` 要求 IDF ≥ 5.3，本工程锁 6.1）。

## 为什么不用 Zephyr

- Zephyr `drivers/video/Kconfig.esp32_dvp`：`VIDEO_ESP32` 依赖
  `DT_HAS_ESPRESSIF_ESP32_LCD_CAM_DVP_ENABLED`，注释写明 *for the esp32s3*；
- 经典 ESP32 没有 LCD_CAM 外设，摄像头是 I2S+DMA（`esp32-camera` 的做法），
  Zephyr 上游没有对应驱动；
- Zephyr 的 `boards/aithinker/esp32_cam/esp32_cam_procpu.dts` 里没有 camera 节点。

想在 Zephyr 里做摄像头，需要换 **ESP32-S3**（如 `esp32s3_eye`、`xiao_esp32s3` Sense）。
