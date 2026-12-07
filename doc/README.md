# O431 开发注意事项

本文集中记录代码注释里不再展开的关键约束、接线、协议和踩坑。
日常细节以各模块 README 和 `doc/` 下其它文档为准。

---

## 1. 一键启停

```bash
./o431.sh start              # MQTT + 后端 + 前端
./o431.sh start --with-yolo  # 额外启动 YOLO
./o431.sh stop
./o431.sh restart
./o431.sh status
./o431.sh logs [broker|backend|frontend|yolo]
```

- 服务用 `setsid` 脱离终端，PID 和日志在 `.cache/run/`。
- 后端必须使用 `O431_backend/build-sqlite/O431_backend`；旧的 `build/O431_backend` 链接的
  Drogon 没有 SQLite，启动会直接 `FATAL No database is supported by drogon`。
- 本机开发 broker 监听 `0.0.0.0:1884`。Ubuntu 的 mosquitto 受 AppArmor 限制，
  脚本会自动把 `/usr/sbin/mosquitto` 复制到 `/tmp/mosquitto-o431` 再启动。
- 前端 `5173`，后端 `5555`，MQTT `1884`，YOLO `8765`。

---

## 2. 板间链路

| 信号 | STM32F407 | ESP32 / ESP32-S3 |
|---|---|---|
| STM32 TX → ESP32 RX | PD5（USART2_TX） | GPIO13（UART2 RX） |
| STM32 RX ← ESP32 TX | PD6（USART2_RX） | GPIO14（UART2 TX） |
| GND | GND | GND |

- 参数固定为 **460800 8N1**，TX/RX 必须交叉，必须共地。
- ESP32 侧使用 `UART_NUM_2`；不要占用 UART0（烧录/日志口）。
- ESP32-S3 的 GPIO13/14 若被开发板外设占用，需要改
  `esp32_test/main/uart_bridge.c` 的 `BRIDGE_PIN_RX/TX` 并重新编译。

---

## 3. 统一遥测帧与 MQTT

统一帧定义在 `shared/telemetry/telemetry_frame.h`，STM32 组帧、ESP32 转发、
后端解析三处必须同步修改。

```
0x4F | ver 0x01 | type | flags | session(u16 LE) | tsMs(u32 LE) | len(u16 LE) | payload | XOR
```

- 类型：`0x01` 视频、`0x02` 热成像、`0x03` 环境、`0x04` CMD、`0x05` ACK。
- 热成像负载 1536 B，完整帧 1549 B；环境帧 25 B。
- 环境帧 `reserved[0]` 报警状态，`reserved[1]` 气体无效，`reserved[2]` DO 模式。
- 下行命令：体温阈值 `0x01`、手动报警 `0x02`、校时 `0x03`、亮度 `0x04`、
  主题 `0x05`、蜂鸣器测试 `0x06`、上报速率 `0x07`、气体 AO/DO `0x08`、查询设置 `0x7F`。
- 气体 DO 模式没有 ppm：STM32 把报警映射成 200 ppm、正常映射成 0 ppm，
  同时通过 `alarmState` 上报，前端只显示“DO 正常 / DO 报警”。

MQTT 主题：

```
o431/<dev>/thermal   统一帧 0x02，QoS0
o431/<dev>/env       统一帧 0x03，QoS1
o431/<dev>/status    {"online":true}，QoS1 + retain + LWT
o431/<dev>/ack       指令回执 JSON
o431/<dev>/cmd       后端下行 JSON
```

- `<dev>` 是 ESP32 STA MAC 后 3 字节，例如 `edf264`。
- `status` / `ack` / `cmd` 是纯 JSON，不套统一帧。
- 生产环境不要直接暴露 1883；用隧道或 8883 + TLS，并配置账号/ACL。

---

## 4. STM32 注意事项

- **I2C1（PB6/PB7，400 kHz）** 同时挂 AHT20（0x38）和 MLX90642（0x66），
  两者共用总线，任一模块接线/供电异常都可能影响另一颗。
- AHT20 失败时固件会把 `air_valid=false`，当前环境帧只在 `air_valid` 为真时发送，
  因此 AHT20 掉线会连带气体/温湿度一起不上报。
- **MQ-5 接 PA1（ADC1_IN1）**。模块 DO 是 5V 逻辑时，进 PA1 前必须分压到 ≤3.3V；
  当前固件按 DO 模式、低电平报警处理，用 ADC 原始值做阈值/滞回判断。
- MQ-5 加热丝和 4 颗 WS2812 都吃 5V，供电建议 ≥2A；电源跌落会导致 AHT20/ESP32 异常。
- WS2812 是四灯模块，`chain-length = 4`，四颗同色；数据线 PB15（SPI2 MOSI），
  SCK PB13 只作测试点。
- 屏幕 SPI1 故意不开 DMA（开 DMA 后初始化失败），背光 PB8 是反相 PWM；
  屏是 RGB565X，LVGL 按 `RGB565_SWAPPED` 渲染，不要同时开 `CONFIG_LV_COLOR_16_SWAP`。
- LVGL 内存池至少 32 KB，主栈 12 KB；display 没就绪时要先判断 `lv_is_initialized()`，
  否则会在堆分配里踩野指针。
- FT6336 在软件 I2C（PD10/PE13，0x38），坐标默认 swap_xy + invert_x + invert_y；
  复位与 LCD_RST(PE1) 共用。AP3216C 同总线 0x1E，0x0A..0x0F 一次 burst 读 6 字节。
- MLX90642 在 I2C1 0x66（可改 0x33），16 位字寻址、高字节在前；读 0x342C 整帧才会清 READY。
  连续模式默认 8 Hz，400 kHz 才够满帧；无效像素 0xCAA6。
- MQ-5 AO 换算 Rs = 20kΩ × (5 − V_B) / V_B，ppm 曲线未标定；采样做 9 点中值和 EMA。
  DO 模式用滞回：首次 ≥1200 为高，之后 ≥1600 高 / ≤800 低，中间保持，连续 2 次才翻转。
- 遥测会话 ID 由 STM32 固定填 0，ESP32 网关负责补会话号；热成像/环境/ACK 共用 UART
  和发送缓冲，组帧+发送必须持锁。热成像约 27-34 ms/帧。
- KEY3=PC13 在 RTC/LSE 域，驱动弱，上电可能误读为按下。
- 最新固件 FLASH 已到约 **95.8%**，继续加功能前先考虑裁剪。
- USART1（PA9/PA10，115200）是调试日志口；USART2 只用于 ESP32 链路。

---

## 5. ESP32 / ESP32-S3 注意事项

- 原 ESP32-CAM 板已损坏，摄像头不可用；`esp32_test/` 是 ESP32-S3 测试网关，
  默认 `O431_ENABLE_CAMERA=0`，只跑 UART + MQTT + 配网 + 校时。
- S3 工具链已安装（`xtensa-esp32s3-elf-gcc`），工程 target 为 `esp32s3`。
- 启用 S3 相机需要：改 `main.c` 的 `O431_ENABLE_CAMERA 1`、按实际 S3 板修改
  `CAM_PIN_*`、在 `main/idf_component.yml` 重新加入 `espressif/esp32-camera`。
- 烧录需要 GPIO0 接 GND 后复位；DAPLink 串口只能提供 TX/RX，不能控制 GPIO0/EN，
  所以必须手动进下载模式。ESP32-CAM 通常用 USB-TTL 接 UART0（GPIO1/3）。
- ESP32-CAM 无板载 USB；S3 开发板通常有原生 USB，Linux 下常见 `/dev/ttyACM*`。
- Wi-Fi 峰值电流约 310 mA，5V 供电不足会触发 `Brownout detector was triggered`。
- 设备 ID 取自 MAC 后 3 字节；换板后 ID 会变（例如 `7ae5b0` → `edf264`），
  前端设备选择器要跟着切换。
- UART 会话号由 ESP32 维护（STM32 固定填 0）；时间戳回跳 >2 s 视为 STM32 重启，会话号 +1。
  收流缓冲按 1549 字节留余量，半帧塞满时丢 1 字节重新同步；STM32 的 ACK 直接转 MQTT ack。
- 相机 WS 上传 `ws(s)://.../api/camera/upload?token=`，自动追加 `device=<MAC后3位>`；
  抓帧/发送任务用深度 1 队列丢旧留新，发送任务栈 20 KB（wss+mbedTLS）。
- 相机自适应码率：目标 2 Mbps，5~30 fps；断线退避 1/2/4/8/16 s。
- wss 依赖正确时间；NTP 用 `pool.ntp.org`，UDP 123 被封时用百度 `Date` 头兜底。
  时间有效后通过 UART2 给 STM32 发 `SET_TIME`（时区 +480 分钟）。
- 配网：首次上电开热点 `O431-CAM-xxxx`，浏览器打开 `http://192.168.4.1`；
  连续快速上电 3 次（间隔 <10 s）强制重新配网，正常跑满 10 s 清零计数。
- 配网是 APSTA + captive portal，空闲 10 分钟无手机连接才超时；表单留空字段继承旧配置，
  密码留空表示不修改。

---

## 6. 后端注意事项

- 使用 Drogon + SQLite。SQLite 版 Drogon 安装在 `~/.local/o431-drogon`，
  后端编译目录为 `O431_backend/build-sqlite`。
- `DeviceRegistry` 按设备 ID 管理 Camera/Thermal/Vision；设备在线判定为
  **摄像头在线 或 热成像在线 或 环境帧在线**。
- 纯网关（S3 无相机）依靠环境帧保持在线；热成像自己的 `online` 仍然只表示热帧。
- 视频留存 1 天、遥测 7 天、报警事件长期保留；磁盘余量不足时优先清理普通录像。
- 相机帧走 WebSocket；Drogon 默认单条 WS 消息上限 128K，超过要调大。
- 相机上传正式链路是 WS `/api/camera/upload?token=`；HTTP `POST /api/camera/frame`
  每帧一次请求会被 RTT 拖慢，只用于调试/旧客户端。录像写纯 JPEG payload，广播转发原始帧。
- 遥测上传 WS `/api/telemetry/upload`，订阅 `/api/telemetry/live`；设备和摄像头复用
  `O431_CAM_TOKEN`。校验和/帧格式错误会直接丢弃并记一次。
- 录像按 10 分钟分段，切段后后台转 H.264；视频接口依赖 Drogon 自动处理 Range 请求。
- 多设备目前只隔离实时通道；录像、事件、设置仍共享，第二阶段再做按设备隔离。
- 设置值本身仍共享；下发目标优先用请求里的 `device`，没有才退回最后上报 status 的设备。
  浮点序列化限制 6 位精度，避免 `35.799999999999997` 这类值。
- 设置页的 `gasInputMode` / `gasDoActiveLow` 会通过 MQTT `apply_settings` 下发给设备；
  默认 `do` + 低电平报警。设备上线时后端会补发一次已保存的设置。
- 报警事件按 `reserved[0]`（0 正常 / 1 预警 / 2 报警）和 buzzer 判定；旧固件没有
  `reserved[0]` 时回退到 buzzer 位，连续 3 个采样才升级为 alarm。
- 录像/转码不能用 `fork()+exec`（多线程会死锁），用 `posix_spawnp`；分段先写 `.mjpeg`，
  切段后后台转 H.264，失败保留 mjpeg。分段与报警保护窗口重叠时标记 pinned。
- 留存环境变量：`O431_VIDEO_RETENTION_HOURS=24`、`O431_TELEMETRY_RETENTION_DAYS=7`、
  `O431_ALARM_RETENTION_DAYS=0`、`O431_RECORDING_SEGMENT_SEC=600`、`O431_DISK_MIN_FREE_PCT=10`。
- 遥测在线阈值 3 秒；YOLO 抽帧限速 200 ms（5 fps），跌倒连续 2 帧确认、3 秒无 fall 帧结束。

---

## 7. 前端注意事项

- 设备选择保存在 `localStorage` 的 `o431.device`。首次加载设备列表时，如果保存的设备
  不存在或离线，会自动切换到当前在线设备；之后用户手动选择不再干预。
- 实时路由：`/api/camera/live`（视频，不带 device）、`/api/telemetry/live?device=`、
  `/api/vision/live?device=`。断线重连分别约 2 s / 2 s / 3 s。
- 环境数据通过 `/api/telemetry/live?device=` WebSocket 接收；热成像单独一帧。
- 帧内时间戳是设备开机计时，不能和 `Date.now()` 直接比；前端用 `envAt` / `thermalAt`
  的到达墙钟计算帧龄。
- 热成像像素为大端 Int16，无效值 `0xcaa6`；录像 MJPEG 按 SOI `FF D8` / EOI `FF D9` 拆帧。
- 视频叠加层按 4:3 内容区居中绘制，对应 `object-fit: contain`。
- 前端事件流只保留最近 60 条；设置保存返回 `published=false` 表示设备离线、上线后补发。
- DO 模式只显示正常/报警，不显示 ppm；`gasInvalid` 才显示无数据。AO 换算公式与固件一致，
  仅用于界面分级，不代表标定浓度。
- 设置页“调试”面板可切换 AO/DO 和报警电平，保存后会下发到 STM32。
- 修改后至少跑一次 `npm run type-check`；Vite HMR 不会暴露类型错误。

---

## 8. YOLO 检测（可选）

```bash
yolo/.yolo/bin/python yolo/detector_service.py --device cpu
```

- 默认端口 `8765`，无 GPU 时用 `--device cpu`。
- 后端通过 `O431_VISION_URL`（默认 `http://127.0.0.1:8765`）访问。
- 检测服务独立进程，未启动时前端视觉面板显示未启用，不影响遥测。

---

## 9. 调试工具

- `O431_backend/tools/push_jpeg.py`：向 `/api/camera/upload` 推裸 JPEG，默认 2 fps；
  单帧默认限 120 KB（Drogon WS 默认上限 128K，超限用 Pillow 压缩）。
- `O431_backend/tools/sim_device.py`：模拟设备发遥测/视频，支持 `--device`、`--once` 等。
- `yolo/detector_service.py`：跌倒/姿态双模型，默认 `--device 0`；无 GPU 用 `--device cpu`。

## 10. 构建环境

- `source ./espidf-env.sh` 后可用 `idf.py`；`IDF_PATH` / `IDF_TOOLS_PATH` 可覆盖。
- `source ./zephyr-env.sh` 后可用 `west`；优先 `<venv>/bin/python -m west`，
  避免工作区搬家后 `bin/west` 的 shebang 失效。
- Zephyr SDK 会在 `~/zephyr-sdk-*` 和 `~/sources/zephyr-sdk-*` 下查找。
- `hal_st` 的 `module.yml` 为 0 字节时，用 `.tools/zephyr_patch/sitecustomize.py` 修复。
- SDK 搬家后 hosttools 的解释器可能指向旧路径，按脚本提示用 `ln -s` 修复。
- 板级 module 有两个 board：`skystar_stm32f407`（核心板+底座）和
  `skystar_stm32f407vet6`（仅核心板）。

## 11. 当前已知问题

- MLX90642 热成像目前 `hasFrame=false`，前端显示“暂无热成像帧”；
  温湿度/气体走环境帧，和热成像不是同一条链路。
- ESP32-CAM 摄像头损坏，S3 测试固件默认不推流。
- 多设备的录像/事件/设置尚未按设备隔离。
- 工作区有大量未提交改动，提交前先确认构建和联调状态。
