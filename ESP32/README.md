# O431 ESP32-CAM 浏览器预览

Ai-Thinker ESP32-CAM（经典 ESP32 + OV2640）通过 Wi-Fi 推流，浏览器实时预览。

> 注意：这是 **ESP-IDF** 工程，不是 Zephyr。
> 原因是 Zephyr 的摄像头驱动 (`VIDEO_ESP32`) 只支持 **ESP32-S3 的 LCD_CAM**，
> 经典 ESP32 没有该外设，上游也没有 `esp32-camera` 的移植。详见文末。

## 功能

- **网页配网**：固件里不硬编码任何 Wi-Fi。第一次上电自动开热点
  `O431-CAM-xxxx`，手机连上后打开 `http://192.168.4.1` 填 Wi-Fi 密码和后端地址，
  保存进 NVS 后自动重启推流。以后想改配置：**快速连续上电 3 次**即重新进配网。
- **上传**：WebSocket 长连接把 JPEG 帧推到后端（`ws://` 或 `wss://`），
  抓帧与发送分两个任务、深度 1 队列丢旧留新，带自适应码率。
- 摄像头：OV2640，QVGA(320x240)，硬件 JPEG，`jpeg_quality = 12`
- **遥测桥**：从 UART2 收 F407 的遥测帧（热成像 32×24 / 环境数据），校验后转发到
  后端的 `/api/telemetry/upload`（独立 WebSocket 连接，不影响相机帧）
- 断线自动重连（退避 1/2/4/8/16 秒循环）

## 目录

```
ESP32/
├── CMakeLists.txt
├── sdkconfig.defaults        # 240MHz + PSRAM + TLS/上行吞吐等配置
├── components/
│   └── dns_server/           # captive portal 用的 DNS 重定向（来自 IDF 示例）
├── main/
│   ├── CMakeLists.txt
│   ├── idf_component.yml     # 声明 espressif/esp32-camera 依赖
│   ├── main.c                # 启动流程 / 相机 / 抓帧与发送任务
│   ├── config_store.{c,h}    # 配置的 NVS 持久化（Wi-Fi、后端地址、上电计数）
│   ├── prov.{c,h}            # SoftAP + DNS + HTTP 配网服务
│   ├── prov_page.html        # 配网页面（EMBED_FILES 嵌进固件）
│   ├── ws_client.{c,h}       # 极简 WebSocket 客户端（ws/wss）
│   └── uart_bridge.{c,h}     # F407 → ESP32 → 后端 的遥测桥
└── README.md
```

## 遥测桥（F407 → 后端）

F407 通过 USART2 持续发两类二进制帧（格式定义见仓库根
[`shared/telemetry/telemetry_frame.h`](../shared/telemetry/telemetry_frame.h)）：

| 帧类型 | 负载 | 周期 |
|---|---|---|
| `0x02` 热成像 | 32×24 个 int16（大端，0.01 °C，无效像素 0xCAA6）= 1536 B | ~400 ms |
| `0x03` 环境数据 | 温湿度 / 气体 / 蜂鸣器 = 12 B | ~500 ms |

接线（460800 8N1，必须共地）：

| F407 | ESP32-CAM |
|---|---|
| PD5（USART2_TX） | GPIO13（UART2 RX） |
| PD6（USART2_RX） | GPIO14（UART2 TX，只上行时可不接） |
| GND | GND |

桥的行为：

- 遥测通道地址**由相机通道地址换路径推导**，不需要另外配网：
  `wss://host/api/camera/upload?token=x` → `wss://host/api/telemetry/upload?token=x`；
- 解析用共享头文件里的 `o431_frame_scan()`，校验和 / 长度不对就丢 1 字节重新同步；
- **会话号由 ESP32 维护**：发现 F407 的时间戳回跳（≈ 它重启过）就自增，并差分更新
  校验和后写回帧头，这样后端不会把重启前后的时间戳混在一起；
- 通道断了走独立退避重连，期间直接丢帧（热成像可丢，不排队）；
- 每 5 秒打个统计：`遥测: 收 N 帧 / 发 M / 丢 K / 错 E，通道在线/断开`。

---

## 配网流程

```
上电
 ├─ 快速连续上电 3 次          → 强制进配网
 ├─ NVS 里没有 Wi-Fi          → 进配网
 └─ 有配置 → 连接（3 次 × 15 秒）
      ├─ 成功 → 等 NTP 对时（仅 wss 需要）→ 开始推流
      └─ 全失败 → 进配网

配网模式：热点 O431-CAM-<MAC后4位>（开放），页面 http://192.168.4.1
          能配 Wi-Fi 名称/密码 和 后端 WebSocket 地址
          只要还有手机连着热点就不会超时；空闲 10 分钟无人连接才重启重试
```

## 准备

1. 安装 **ESP-IDF v5.x**（v4.4+ 也可），并 `source export.sh`。
2. 确保能联网拉取组件 `espressif/esp32-camera`（组件管理器自动下载）。
   离线环境可手动 `git clone https://github.com/espressif/esp32-camera components/esp32-camera`。

```bash
cd /path/to/ESP32
idf.py set-target esp32
```

## 编译 / 烧录 / 监视

AI-Thinker ESP32-CAM 没有板载 USB，需要 **USB-TTL 串口模块**：

| USB-TTL | ESP32-CAM |
|---|---|
| 5V      | 5V        |
| GND     | GND       |
| TX      | U0R (GPIO3) |
| RX      | U0T (GPIO1) |

进入下载模式：把 **GPIO0 接 GND**，按一下板上 RST，然后：

```bash
idf.py -p /dev/ttyUSB0 flash monitor
```

烧录完成后**断开 GPIO0 与 GND**，再按 RST 正常启动。
启动日志会打印设备 IP：

```
I (xxxx) o431_cam: Got IP: 192.168.x.x
I (xxxx) o431_cam: Open http://192.168.x.x/ in your browser
```

## 浏览器预览

手机/电脑连到同一个 Wi-Fi `O431`，浏览器打开：

```
http://<设备IP>/
```

即可看到实时画面。单张抓拍：`http://<设备IP>/jpg`。

## 常用调整

在 `main/main.c` 顶部：

```c
#define CAM_FRAME_SIZE FRAMESIZE_VGA   // 想要更清晰可改 FRAMESIZE_SVGA / FRAMESIZE_HD
#define CAM_JPEG_QUALITY 12            // 0..63，越小越清晰、帧率越低
```

- 如果你的模块 PSRAM 不是标准 4MB，或画面异常，运行 `idf.py menuconfig`
  检查 `Component config -> ESP PSRAM` 与 `Camera` 相关项。
- 如果你的传感器不是 OV2640（例如 OV3660 / OV5640），`esp32-camera` 会自动探测；
  若型号特殊，检查 `main/idf_component.yml` 中的组件版本。

## 为什么不用 Zephyr

- Zephyr `drivers/video/Kconfig.esp32_dvp`：
  `VIDEO_ESP32` 依赖 `DT_HAS_ESPRESSIF_ESP32_LCD_CAM_DVP_ENABLED`，注释写明 *for the esp32s3*。
- 经典 ESP32 没有 LCD_CAM 外设，其摄像头是 I2S+DMA（esp32-camera 的做法），
  Zephyr 上游没有对应驱动。
- Zephyr 的 `boards/aithinker/esp32_cam/esp32_cam_procpu.dts` 里也没有 camera 节点。

想在 Zephyr 里做摄像头，需要换成 **ESP32-S3** 的板子，例如：
`esp32s3_eye`、`xiao_esp32s3`（Sense 版本），这些在 Zephyr 里有官方 OV2640 + DVP 支持。
