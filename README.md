# O431 双光融合项目

面向 **「本地设备 + 边缘服务器」** 架构的嵌入式热成像 / 视觉采集系统。

本地设备由 **STM32F407VET6** 主控与 **ESP32-CAM** 组成，负责热阵列采集、触摸屏交互、
相机取像与 WiFi 上行；边缘服务器（**泰山派 3M-RK3576**）运行本仓库的后端与前端，
完成帧汇聚、录像存储、热成像解码、浏览器实时预览，以及可选的 YOLO 跌倒检测。

---

## 系统架构

```
MLX90642 32x24 热阵列 ──I2C1──> STM32F407VET6 ──USART2(PD5/PD6)──> ESP32-CAM
AHT20 / AP3216C ───────┘          │ 2.0" 屏(SPI1) + 触摸(FT6336)      │
                                  └ 背光 PWM(TIM10_CH1)              ├─ 相机 JPEG ──WebSocket──┐
                                                                     └─ 热成像/环境/指令 ──MQTT ┤
                                                                                                ▼
                                   泰山派 3M-RK3576（Drogon 后端 + Vue 前端）────────────> 云
                                   ├─ MQTT broker（mosquitto :1884）：订阅遥测 / 下发指令
                                   └─ cloudflared 隧道对外
```

**主干数据流**：热阵列 → F407 → ESP32-CAM →「相机走 WebSocket、遥测/指令走 MQTT」→ RK3576 后端 → 浏览器 / 云。

**各节点挂载**：

- **STM32F407VET6**（主控）
  - `I2C1` ← MLX90642 热阵列（BCA 45°×35°）+ AHT20 温湿度
  - `SPI1` / `I2C` → 2.0″ 触摸屏（ST7789V2 + FT6336，POGO PIN）
  - `TIM10_CH1` → 背光 PWM（PB8）
  - `SDIO` → TF 卡（本地日志，规划中）
  - `USART2`（PD5/PD6）↔ ESP32-CAM UART2（GPIO13/14）
- **ESP32-CAM**（本地设备的唯一 WiFi 出口）
  - OV2640 取像，硬件 JPEG，逐帧 JPEG over WebSocket 上行
  - F407 的遥测帧（热成像 + 环境数据）与设备指令走 MQTT
- **MQTT broker**（mosquitto）
  - 开发配置：[`O431_backend/deploy/mqtt/`](O431_backend/deploy/mqtt)，监听 `0.0.0.0:1884`
  - 设备与后端都连它：主题 `o431/<dev>/thermal|env|status|ack|cmd`
- **泰山派 3M-RK3576**（边缘服务器）
  - `O431_backend`：帧汇聚、录像落盘、WebSocket 转发、遥测解码、MQTT 订阅与指令下发
  - `O431_frontend`：浏览器端实时监控、录像回放、事件日志与设置
  - `yolo/detector_service.py`（可选）：独立 Python 检测服务，后端按 5 fps 抽帧调用
  - Cloudflare Tunnel 对外暴露

**链路约束**：F407 不直接联网，与泰山派之间**没有任何物理连线**；两者分处同一局域网，
所有上行流量由 ESP32-CAM 承载：相机帧走 WebSocket 到后端，遥测/指令走同一网段的 MQTT broker。

**板间遥测链路**（已实现）：F407 每 ~400 ms 发一帧热成像（1549 字节）、每 ~500 ms 发一帧
环境数据（25 字节），ESP32-CAM 校验/补会话号后发布到 MQTT（`o431/<dev>/thermal|env`），
后端订阅解码。通道分工与主题表见 [`doc/MQTT通道.md`](doc/MQTT通道.md)。

| 信号 | F407 | ESP32-CAM | 说明 |
|---|---|---|---|
| F407 TX → ESP32 RX | PD5（USART2_TX） | GPIO13（UART2 RX） | 460800 8N1，必须共地 |
| F407 RX ← ESP32 TX | PD6（USART2_RX） | GPIO14（UART2 TX） | 下行指令 / 校时 / ACK 必需 |
| GND | GND | GND | 必须共地 |

帧格式在 [`shared/telemetry/telemetry_frame.h`](shared/telemetry/telemetry_frame.h)
统一维护（STM32 组帧、ESP32 转发、后端 `TelemetryFrame.h` 解析三处一致）。

**下行指令 / 校时**：ESP32 通过同一条 UART2 往 STM32 发统一帧 `0x04`（CMD），
STM32 回 `0x05`（ACK）。已实现：体温阈值、手动报警、NTP 校时、屏幕亮度、主题、
蜂鸣器自检、查询设置。ESP32 优先走 NTP；失败时用 `http://www.baidu.com/` 的
`Date` 响应头兜底，时间有效后发 `SET_TIME`，之后每 10 分钟以及检测到 F407 重启
（时间戳回跳）时补发；时区默认 UTC+8。
主机端交叉校验：

```bash
g++ -std=c++17 -I shared/telemetry -I O431_backend/models \
    shared/telemetry/test_telemetry_frame.cc -o /tmp/tel_test && /tmp/tel_test
```

硬件与协议文档：

| 文档 | 内容 |
|---|---|
| [`doc/README.md`](doc/README.md) | **开发注意事项**：接线、协议、构建、联调踩坑（代码注释的详细版） |
| [`doc/硬件配置总览.md`](doc/硬件配置总览.md) | **以代码为准**的硬件/接口总览（引脚、总线、帧格式、差异清单） |
| [`doc/STM32F407引脚分配.md`](doc/STM32F407引脚分配.md) | 引脚分配 v3.2（已按实现校正） |
| [`doc/MLX90642帧格式.md`](doc/MLX90642帧格式.md) | 传感器原始帧 + 线上统一帧，含示意图与生成脚本 |
| [`doc/MQTT通道.md`](doc/MQTT通道.md) | broker 部署、主题/QoS/retain、设备与后端实现、联调步骤 |
| [`doc/pic/`](doc/pic) | 屏幕 UI 设计稿（[`index.html`](doc/pic/index.html) 可交互，[`preview.png`](doc/pic/preview.png) 预览图） |
| [`doc/tools/`](doc/tools) | 文档配图生成脚本（Python + OpenCV / C++） |

---

## 仓库结构

```
.
├── O431_backend/     Drogon + SQLite 边缘服务器后端（MQTT 订阅 + 指令下发 + YOLO 桥）
├── O431_frontend/    Vue 3 + Vite 浏览器前端（实时监控 / 录像回放 / 事件 / 设置）
├── STM32/            Zephyr 应用：F407 主控固件（LVGL 仪表盘 + 传感器驱动）
├── ESP32/            ESP-IDF 应用：ESP32-CAM 固件（相机 WS + MQTT 遥测/指令）
├── yolo/             可选 YOLO 检测服务（跌倒 / 姿态，独立 Python 进程）
├── shared/           设备与后端共用的二进制协议定义（统一帧格式）
├── doc/              硬件 / 协议文档
│   ├── 硬件配置总览.md        以代码为准的硬件与接口总览
│   ├── STM32F407引脚分配.md    引脚分配 v3.2
│   ├── MLX90642帧格式.md       热成像两层帧格式 + 示意图
│   ├── MQTT通道.md             MQTT broker / 主题 / 联调
│   ├── pic/                  屏幕 UI 设计稿（HTML + 预览图）
│   └── tools/                文档配图生成脚本（Python / OpenCV / C++）
├── .tools/           本地 Zephyr 工具链补丁
├── zephyr-env.sh     Zephyr / west 环境脚本
└── espidf-env.sh     ESP-IDF 环境脚本
```

### 本仓库**不含**以下内容

| 内容 | 原因 | 位置 |
|---|---|---|
| `O431_zephyr_skystar_stm32f407/` | Zephyr 板级 module，独立仓库维护 | [jn1904/O431_zephyr_skystar_stm32f407](https://github.com/jn1904/O431_zephyr_skystar_stm32f407) |

> `STM32/` 依赖上述板级 module（提供 `skystar_stm32f407vet6` 板级定义），
> 构建前需先放进 west workspace。

---

## 快速开始

| 子项目 | 一条命令 | 输出 |
|---|---|---|
| MQTT broker | `O431_backend/deploy/mqtt/start-dev-broker.sh` | `0.0.0.0:1884`（mosquitto） |
| 后端 | `cd O431_backend && cmake -B build -S . && cmake --build build -j` | `./build/O431_backend`（:5555） |
| 前端 | `cd O431_frontend && npm i && npm run dev` | http://localhost:5173 |
| YOLO 检测服务（可选） | `yolo/.yolo/bin/python yolo/detector_service.py` | `127.0.0.1:8765` |
| STM32 | `source ./zephyr-env.sh && cd STM32 && west build -b skystar_stm32f407vet6 && west flash` | 屏上仪表盘 |
| ESP32 | `source ./espidf-env.sh && cd ESP32 && idf.py build && idf.py -p /dev/ttyUSB0 flash monitor` | 相机推流 |

---

## O431_backend

Drogon + SQLite 后端。既提供任务管理 REST CRUD，也承担相机帧汇聚、**自动分段录像**、
热成像遥测解码与归档、WebSocket 实时转发、**报警事件与留存清理**，以及可选的 YOLO 检测桥。

### 构建 / 运行

依赖 **Drogon**（`find_package(Drogon CONFIG REQUIRED)`）与 C++17 以上编译器
（检测到 `std::any` / `std::string_view` / `<coroutine>` 时自动升到 C++20）。
录像转码需要运行期存在 **ffmpeg**。

```bash
cd O431_backend
cmake -B build -S .
cmake --build build -j
./build/O431_backend          # 监听 0.0.0.0:5555
```

启动时自动 `CREATE TABLE IF NOT EXISTS`，并创建录像目录。

### REST 接口

**任务管理**

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/api/tasks` | 列出任务（`?done=true` / `?done=false` 过滤） |
| GET | `/api/tasks/{id}` | 查询单个任务 |
| POST | `/api/tasks` | 新建任务 `{"title":"...","description":"..."}` |
| PUT | `/api/tasks/{id}` | 全量更新 `{"title","description","done"}` |
| DELETE | `/api/tasks/{id}` | 删除任务 |

**相机与录像**

| 方法 | 路径 | 说明 |
|---|---|---|
| POST | `/api/camera/frame` | ESP32 上传一帧 JPEG（需 `X-Auth-Token`） |
| GET | `/api/camera/latest` | 最新一帧 JPEG |
| GET | `/api/camera/status` | 在线状态 / fps / 录制状态 |
| POST | `/api/recordings/start` | 开始/恢复自动分段录像，body 可选 `{"name":"..."}` |
| POST | `/api/recordings/stop` | 停止当前分段（同步转码 + 入库） |
| GET | `/api/recordings` | 分段列表（`kind=video|alarm`、`pinned`、`eventId`、起止时间） |
| GET | `/api/recordings/{id}` | 单个分段信息 |
| GET | `/api/recordings/{id}/video` | 分段文件（支持 Range 分段请求） |
| DELETE | `/api/recordings/{id}` | 删除分段 |

**热成像遥测**

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/api/thermal/latest` | 最新一帧（原样返回统一帧格式，含 12 字节头） |
| GET | `/api/thermal/status` | 在线 / fps / 会话 ID / 最新环境数据（别名 `/api/telemetry/status`） |

**存储 / 报警事件**

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/api/storage/status` | 留存策略、磁盘余量、清理统计、遥测计数 |
| GET | `/api/events?limit=200&type=fall\|gas` | 报警事件列表（可按类型过滤） |
| GET | `/api/events/{id}` | 单个事件 |
| GET | `/api/events/{id}/snapshot` | 报警瞬间的相机 JPEG |
| GET | `/api/events/{id}/thermal` | 报警瞬间的热成像原始帧 |
| DELETE | `/api/events/{id}` | 删除事件及其关联录像/快照 |

**设备控制（指令走 MQTT）**

| 方法 | 路径 | 说明 |
|---|---|---|
| POST | `/api/device/cmd` | `{"device":"3f2a1c","cmd":"ping"}` → 发布到 `<prefix>/<dev>/cmd` |
| POST | `/api/device/alarm` | 手动报警 `{"device":"aaa111","on":true,"seconds":10}` → ESP32 → STM32 蜂鸣器 |
| GET | `/api/device/status?device=aaa111` | 指定设备的 MQTT status / ack |
| GET | `/api/devices` | 多设备列表（实时画面/遥测/在线状态） |

**多设备（第一阶段）**：ESP32 在相机 WebSocket 上带
`device=<WiFi MAC 后 3 字节>`；后端按设备分别维护 `CameraService` /
`ThermalService` / `VisionService`，`/api/camera/*`、`/api/thermal/*`、
`/api/vision/*`、`/api/device/status` 都支持 `?device=`。前端侧边栏有设备选择器。
录像/事件/设置目前仍共享：录像文件名和名称带 `[device]` 前缀，设置下发目标是当前
选中设备（值本身仍共享）。旧固件（不带 device）归到 `default`，重新烧录后才会
使用 MAC 设备 ID。

**设备设置**

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/api/settings` | 当前设置（体温阈值 / 亮度 / 主题 / 气体阈值） |
| PUT | `/api/settings` | 保存并下发；设备离线时保存，上线后自动补发 |

**视觉检测（可选）**

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/api/vision/status` | 开关状态、请求/错误计数、最近一次检测结果 |
| POST | `/api/vision/enable` | `{"enabled": true\|false}` 开关检测 |

**示例**：`/api/hello`、`/api/echo?name=x`、`/api/health`。

### WebSocket 接口

| 路径 | 角色 | 说明 |
|---|---|---|
| `/api/camera/upload?token=xxx` | ESP32 上传端 | 推送二进制 JPEG 帧 |
| `/api/camera/live` | 浏览器订阅端 | 实时接收每一帧 |
| `/api/telemetry/upload?token=xxx` | 设备遥测上传端（兼容保留） | 推送统一帧；设备已改走 MQTT，此接口留给旧固件/调试 |
| `/api/telemetry/live` | 浏览器订阅端 | 实时接收热成像与环境帧 |
| `/api/vision/live` | 浏览器订阅端 | 接收 YOLO 检测结果 JSON（文本消息） |

长连接把「每帧一个 RTT」消掉，帧率不再被网络延迟限制。上传端按 token 校验，
校验失败直接 `shutdown` 连接。遥测与相机复用同一个 `O431_CAM_TOKEN`。

### MQTT 通道

除相机 WebSocket 外的全部设备数据与指令都走 MQTT（broker 部署与联调见
[`doc/MQTT通道.md`](doc/MQTT通道.md)）：

| 主题 | 方向 | 负载 | QoS / retain |
|---|---|---|---|
| `o431/<dev>/thermal` | 设备 → 后端 | 统一帧 `0x02`（1549 B） | 0 / — |
| `o431/<dev>/env` | 设备 → 后端 | 统一帧 `0x03`（25 B） | 1 / — |
| `o431/<dev>/status` | 设备 → 后端 | `{"online":true}` | 1 / retain（LWT 兜底 offline） |
| `o431/<dev>/ack` | 设备 → 后端 | `{"ack":"ping","ok":true}` | 1 / — |
| `o431/<dev>/cmd` | 后端 → 设备 | `{"cmd":"reboot"}` | 1 / — |

`<dev>` = WiFi STA MAC 后 3 字节小写 hex。后端把收到的遥测帧照旧通过
`/api/telemetry/live` 广播给浏览器 —— 前端不需要感知 MQTT。
broker 配置在 [`O431_backend/deploy/mqtt/`](O431_backend/deploy/mqtt)（开发实例 `0.0.0.0:1884`）。

### 遥测统一帧格式

设备 → 后端的所有数据（视频 / 热成像 / 环境）共用一套头，便于前端按时间戳关联
热成像与视频（当前前端把最新热成像帧叠加到最新视频帧，未做严格时间戳配对）。
定义见 [`models/TelemetryFrame.h`](O431_backend/models/TelemetryFrame.h)：

| 偏移 | 长度 | 字段 |
|---|---|---|
| 0 | 1 | 魔数 `'O'`（0x4F） |
| 1 | 1 | 版本 0x01 |
| 2 | 1 | 类型：0x01=视频 JPEG、0x02=热成像、0x03=环境 |
| 3 | 1 | 标志（保留） |
| 4 | 2 | 会话 ID（u16 小端，设备每次上电换一个） |
| 6 | 4 | 时间戳 ms（u32 小端，设备单调时钟） |
| 10 | 2 | 负载长度（u16 小端） |
| 12 | N | 负载 |
| 12+N | 1 | 校验和（前 12+N 字节的 XOR） |

- **热成像负载**：32×24 = 768 个 `int16`（大端），单位 0.01 °C，行主序，共 1536 字节；
  无效像素为 `0xCAA6`。
- **环境负载**：12 字节，AHT20 温湿度 / MQ-5 气体 ADC 原始值 / 蜂鸣器状态（见 `ThermalService`）。
- **为什么带会话 ID**：设备时间戳是开机计时，重启会归零；没有会话 ID 时后端缓冲里
  重启前后的帧会按时间戳错配。

后端只保留「最新一帧」供首次加载与状态查询，实时流直接转发给浏览器、不排队
（热成像可丢数据，积压只会让画面越来越旧）。

### YOLO 视觉检测（可选）

相机帧可送 YOLO 做跌倒 / 姿态判断。检测在**独立 Python 服务**里跑（后端不链接 torch），
后端按 5 fps 抽帧 POST 过去，结果经 WebSocket 广播给浏览器叠加框。

```bash
# 首次使用：建独立虚拟环境（.yolo/ 已加入 .gitignore，不入库）
python3 -m venv yolo/.yolo
yolo/.yolo/bin/pip install ultralytics

yolo/.yolo/bin/python yolo/detector_service.py     # 127.0.0.1:8765
yolo/.yolo/bin/python yolo/detector_service.py --device cpu   # 无 GPU 时
```

模型：`yolo/fall/best.pt`（fall / no fall 检测）、`yolo/pose/best.pt`（laying / standing 姿态）。

| 接口 | 说明 |
|---|---|
| `GET /api/vision/status` | 开关状态、请求/错误计数、最近一次检测结果 |
| `POST /api/vision/enable` | `{"enabled": true\|false}` 开关（前端视频面板右上角同款开关） |
| `WS /api/vision/live` | 检测结果 JSON 广播（坐标已归一化到 0~1，前端直接叠加） |

后端环境变量：`O431_VISION_URL`（默认 `http://127.0.0.1:8765`）、`O431_VISION_ENABLED`
（默认 0；关闭时后端不向检测服务发任何请求）。

前端：「实时监控 → 实时视频」标题栏右侧的 **YOLO** 开关；开启后视频上叠加检测框
（跌倒红 / 躺卧黄 / 站立、正常绿），有 fall 目标时标题栏显示红色「跌倒」徽标。

后端会把连续 2 帧 fall（约 0.4 s）确认成一次 **跌倒事件**，写入 `alarm_events`
（`type=fall`，含检测框/置信度、帧数、相机 JPEG 和热成像快照），并在 3 秒无 fall 后结束。
事件同样参与录像片段 pin 和长期留存。前端「事件日志」页左侧显示后端历史（可按跌倒/气体过滤），
右侧保留浏览器实时事件流。

### 设备模拟器

设备侧串口→WiFi 已接通（ESP32 走 MQTT）；没有硬件时用模拟器灌数据：

```bash
cd O431_backend
python3 tools/sim_device.py                 # 热成像 + 环境数据
python3 tools/sim_device.py --thermal-hz 15 # 指定频率
python3 tools/sim_device.py --video         # 同时推视频帧（需要 pillow）
python3 tools/sim_device.py --once          # 只发一帧，快速验证
```

### 环境变量

| 变量 | 默认值 | 说明 |
|---|---|---|
| `O431_PORT` | `5555` | HTTP / WebSocket 监听端口 |
| `O431_DB` | `./tasks.db` | SQLite 数据库文件路径 |
| `O431_RECORDINGS_DIR` | `./recordings` | 录像目录（报警快照在 `events/`） |
| `O431_DATA_DIR` | `./data` | 热成像 / 环境归档目录 |
| `O431_VIDEO_RETENTION_HOURS` | `24` | 普通录像保留小时数 |
| `O431_TELEMETRY_RETENTION_DAYS` | `7` | 热成像 / 环境归档保留天数 |
| `O431_ALARM_RETENTION_DAYS` | `0` | 报警事件保留天数，`0` = 永久 |
| `O431_ALARM_QUOTA_GB` | `0` | 报警片段总配额（GB，`0` = 不限） |
| `O431_DISK_MIN_FREE_PCT` | `10` | 磁盘最低剩余百分比 |
| `O431_RECORDING_SEGMENT_SEC` | `600` | 自动录像分段秒数（最小 30） |
| `O431_RECORD_AUTO` | `1` | 启动后自动分段录像 |
| `O431_ALARM_PRE_SEC` / `O431_ALARM_POST_SEC` | `30` / `60` | 报警前后保护的录像窗口 |
| `O431_CAM_TOKEN` | `o431-cam-token` | 相机 / 遥测上传鉴权 token |
| `O431_FFMPEG` | `ffmpeg` | ffmpeg 可执行文件路径 |
| `O431_MQTT_HOST` | `127.0.0.1` | MQTT broker 地址 |
| `O431_MQTT_PORT` | `1884` | MQTT broker 端口 |
| `O431_MQTT_USER` / `O431_MQTT_PASS` | 空 | MQTT 认证（空 = 匿名） |
| `O431_MQTT_PREFIX` | `o431` | 主题前缀 |
| `O431_MQTT_VIDEO` | `0` | 置 1 时也订阅视频主题（JPEG 走 MQTT） |
| `O431_MQTT_CLIENT_ID` | `o431-backend` | MQTT client id |
| `O431_VISION_URL` | `http://127.0.0.1:8765` | YOLO 检测服务地址 |
| `O431_VISION_ENABLED` | `0` | 置 1 时启动即开启检测（也可由前端开关切换） |

> **部署注意**：`O431_CAM_TOKEN` 出厂默认值仅供联调，实际部署务必用环境变量覆盖。

### 数据表

```sql
CREATE TABLE tasks (
  id          INTEGER PRIMARY KEY AUTOINCREMENT,
  title       TEXT NOT NULL,
  description TEXT NOT NULL DEFAULT '',
  done        INTEGER NOT NULL DEFAULT 0,
  created_at  TEXT NOT NULL DEFAULT (datetime('now','localtime')),
  updated_at  TEXT NOT NULL DEFAULT (datetime('now','localtime'))
);
```

录像元数据由 `RecordingRepository` 单独建表（recordings：name / file /
frame_count / fps / size_bytes / duration_ms / created_at / **started_at_ms /
ended_at_ms / kind / pinned / event_id**）。录像按 `O431_RECORDING_SEGMENT_SEC`
自动分段，先落 `.mjpeg`，切段后由后台线程调 ffmpeg 转 H.264 `.mp4`
（**转码失败则保留 `.mjpeg`**）。

报警事件表 `alarm_events` 记录类型 / 等级 / 起止时间 / 环境快照 / 热成像与相机
快照文件；与事件保护窗口重叠的录像分段 `pinned=1`，普通留存不会删除。

**留存策略**：普通录像 1 天、热成像/环境归档 7 天、报警事件长期保留（可配置），
启动及每 10 分钟清理一次，磁盘余量低于阈值时先删最旧普通录像、再删最旧事件。
遥测归档按小时写入 `$O431_DATA_DIR/{thermal,env}/YYYYMMDD-HH.bin`，每条
`u64 wallMs | u16 session | u32 tsMs | u16 len | payload`。

---

## O431_frontend

Vue 3 + Vite + TypeScript。单页应用，左侧边栏切换「实时监控 / 录像回放 / 事件日志」，
底部进入「设置」；支持浅色 / 深色主题、全屏和手动刷新。

```bash
cd O431_frontend
npm install
npm run dev        # http://localhost:5173
npm run build      # 类型检查 + 生产构建
npm run preview
```

| 脚本 | 作用 |
|---|---|
| `npm run dev` | 开发服务器 |
| `npm run build` | `type-check` + `build-only` |
| `npm run test:unit` | Vitest 单元测试 |
| `npm run lint` | oxlint + eslint |
| `npm run format` | Prettier |

开发服务器把 `/api` 反代到 `http://127.0.0.1:5555`（可用 `O431_BACKEND` 覆盖），并开启
`ws: true` 以转发 `/api/camera/live`、`/api/telemetry/live`、`/api/vision/live` 的 WebSocket，
因此前端无需处理跨域。`vite.config.ts` 的 `allowedHosts` 含 `.o431.dpdns.org`，便于经隧道访问。

| 视图 / 组件 | 职责 |
|---|---|
| `views/MonitorView.vue` | 实时监控：视频 + 热成像伪彩叠加 + YOLO 检测框 + 传感器侧栏 |
| `views/RecordingsView.vue` | 录像回放：录制控制、录像列表、播放与删除 |
| `views/EventsView.vue` | 后端事件历史（气体/手动/跌倒 + 快照，可按类型过滤）+ 浏览器实时事件流 |
| `views/SettingsView.vue` | 主题、默认叠加开关、气体阈值说明、**体温阈值 / 亮度 / 设备主题 / 手动报警**、数据源状态 |
| `components/VideoPanel.vue` | WebSocket 视频渲染 + Canvas 热成像/检测框叠加 |
| `components/MjpegPlayer.vue` | 录像播放（MJPEG / MP4） |
| `components/SensorPanel.vue` | 环境温湿度、热成像最高温、MQ-5 气体、MQTT 状态 |
| `store.ts` | 全局状态、状态轮询、遥测 / YOLO WebSocket、事件流 |

热成像渲染已实现：`/api/telemetry/live` 收到 0x02 帧后解码 32×24 像素，用伪彩写入离屏
Canvas，再按 4:3 内容区放大叠加到视频上（默认 62% 不透明度）。监控页与设置页都能开关
叠加；`/api/thermal/latest` 保留给首次加载与状态查询。

---

## STM32（Zephyr 应用）

C++17 Zephyr 应用：F407 主控固件，LVGL v9 仪表盘 + 6 路自研驱动（AHT20 走
上游 sensor 驱动），界面按
[`doc/pic/index.html`](doc/pic/index.html) 的设计稿实现（320×240 横屏）。

### 驱动一览

| 模块 | 总线 / 外设 | 说明 |
|---|---|---|
| [`src/hardware/st7789v2`](STM32/src/hardware/st7789v2) | SPI1 + TIM10_CH1 | 2.0″ ST7789V2；横屏 320×240（MADCTL `0xA0`）；背光 PWM 10 kHz、低电平点亮 |
| [`src/hardware/ft6336`](STM32/src/hardware/ft6336) | 软件 I2C + INT | FT6336 触摸，寄存器级读写，坐标映射在驱动内，并创建 LVGL indev |
| [`src/hardware/ap3216`](STM32/src/hardware/ap3216) | 软件 I2C | AP3216C 环境光 / 接近 / 红外（0x1E） |
| 上游 `sensor/dht20`（无自研目录） | I2C1 | AHT20 温湿度（0x38）：Zephyr sensor API + CRC 校验（`CONFIG_DHT20_CRC`），采样在独立线程（上游 fetch 内含 80 ms 阻塞等待） |
| [`src/hardware/mlx90642`](STM32/src/hardware/mlx90642) | I2C1 | MLX90642 32×24 热阵列（0x66；SA 接地时 0x33），16 位块读，独立采样线程 |
| [`src/hardware/gas`](STM32/src/hardware/gas) | ADC1_IN1（PA1） | MQ-5 可燃气体：载板 R7/R8 分压，Rs→ppm 幂律估算（默认常数未标定，见 `mq5.h`） |
| [`src/hardware/buzzer`](STM32/src/hardware/buzzer) | GPIO（PD12） | 有源蜂鸣器：载板 AO3400A 低边、高电平响；气体报警联动（≥200 ppm 连续 / 50~200 ppm 断续） |
| 上游 `led_strip`（无自研目录）+ [`src/hardware/ws2812`](STM32/src/hardware/ws2812) | SPI2（PB15 → DIN） | WS2812 状态灯：正常绿 / 预警黄呼吸 / 报警红闪；控制台 `led_strip` 命令可联调 |
| [`src/ui`](STM32/src/ui) | — | 仪表盘页面 + 子集中文字体 |
| [`src/telemetry`](STM32/src/telemetry) | USART2（PD5/PD6） | 板间遥测：热成像帧在 MLX 线程发、环境帧在 uiTick 发 |

### 界面

320×240 横屏仪表盘，布局对应设计稿：

- 顶栏：品牌图标 + 「环境监测 / ENV MONITOR」、时钟、在线状态、**配色切换按钮**；
- 气温卡（大号数字 + 舒适/偏冷/偏热胶囊 + 今日区间 + 迷你趋势曲线）；
- 湿度 / 光照两张小卡（底部 2px 进度条）；
- 体温初检（热阵列最热像素，状态胶囊 + 参考区间）；
- 气体报警（MQ-5 实测浓度与状态：<50 安全 / 50~200 预警 / ≥200 报警；未预热或未接时显示「无数据」）。

**浅色 / 深色两套主题**可随时切换，两种入口等价：屏右上角按钮，或按键 **KEY1 = PA0**
（30 ms 轮询 + 消抖）。切换方式：换调色板指针 → 清页面 → 按新配色重建（30 ms 内生效）。

扩展板三键（低电平按下，30 ms 轮询，短按/长按）：

| 按键 | 引脚 | 短按 | 长按（≥1.5 s） |
|---|---|---|---|
| KEY1 | PA0 | 切换浅/深主题 | — |
| KEY2 | PE8 | 手动报警开/关（10 s） | 蜂鸣器静音 5 分钟（自动恢复） |
| KEY3 | PC13 | 循环亮度 25/50/75/95% | 熄屏 / 点亮 |

顶栏时钟在收到 ESP32 校时后显示真实时间；未校时前显示开机计时。

中文用 **lv_font_conv + Noto Sans SC** 生成子集字体（12 px / 20 px，仅含页面用字，
共约 13 KB；相比 LVGL 自带全量 CJK 字体省约 290 KB）。

### 运行结构

| 任务 | 触发 | 周期 | 说明 |
|---|---|---|---|
| LVGL 主循环 | `while` + `k_msleep(10)` | 10 ms | 所有 LVGL 调用都在主线程（LVGL 非线程安全） |
| `uiTick` | LVGL timer | 500 ms | 读光感 + 气体（ADC）、按阈值驱动蜂鸣器、组数据、刷新仪表盘、心跳 LED |
| `keyTick` | LVGL timer | 30 ms | KEY1/KEY2/KEY3 轮询 + 消抖 + 短/长按 |
| `themeTimerCb` | LVGL timer | 30 ms | 消费主题切换请求 |
| 遥测 RX | 独立线程（prio 5，2 KB 栈） | 中断 → 20 ms 轮询 | USART2 收 CMD、应用设置、回 ACK |
| MLX 采样 | 独立线程（prio 5，3 KB 栈） | ~400 ms | 读 1.5 KB 帧、算统计、互斥量快照 |
| AHT20 采样 | 独立线程（prio 5，2 KB 栈） | 500 ms 一轮（含 80 ms 转换等待） | 上游 `sensor_sample_fetch` → 互斥量快照（fetch 是阻塞实现，不能进 LVGL 回调） |

应用层是「**单线程 LVGL + 定时轮询**」：中断只做搬运（SPI 刷屏、硬件 I2C 传输），
业务逻辑全部在线程 / 定时器里。

遥测发送时机：热成像帧在 MLX 采样线程里发（一帧约 34 ms，UI 线程优先级更高不受影响），
环境帧在 `uiTick` 里发（25 字节，可忽略）。对端不在线时发送失败只丢帧，不影响本机功能。

### 构建

```bash
source ./zephyr-env.sh

cd STM32
west build -p always -b skystar_stm32f407vet6
west flash
```

串口控制台：**USART1，115200**。

> `west flash` 写完之后可能打印 `Polling target ... failed / Examination failed` ——
> 这是廉价 CMSIS-DAP 在目标复位瞬间掉 SWD 的噪声，只要日志里有 `wrote ... bytes` 就已经
> 写进去了（`west` 退出码仍为 0）。板级 `support/openocd.cfg` 已把 SWD 速率降到
> 1 MHz 并在复位期间再降一档。

### 关键配置位置

| 想改 | 位置 |
|---|---|
| 引脚 / 屏幕方向（MADCTL）/ 背光极性 / KEY1-KEY3 | [`STM32/boards/skystar_stm32f407vet6.overlay`](STM32/boards/skystar_stm32f407vet6.overlay) |
| 背光默认亮度（0~100） | [`st7789.h`](STM32/src/hardware/st7789v2/st7789.h) 的 `kDefaultBrightness` |
| 主题配色 | [`dashboard.cpp`](STM32/src/ui/dashboard.cpp) 的 `kLightPalette` / `kDarkPalette` |
| 触摸坐标映射 | [`ft6336.h`](STM32/src/hardware/ft6336/ft6336.h) 的 `Mapping` |
| 主线程栈 / LVGL 对象池 / 渲染缓冲 | [`STM32/prj.conf`](STM32/prj.conf) |

**屏幕方向**：四个旋转角度对应 `mdac = 0x00 / 0x60 / 0xC0 / 0xA0`（0°/90°/180°/270°），
横屏用 `0x60` 或 `0xA0`（两者相差 180°）；注意 `0xE0` 是**镜像**，不是旋转。

### 已知限制 / TODO

- **MQ-5 浓度未标定**：ppm 由默认常数（R0 = 50 kΩ、LPG 曲线）估算，仅供界面与报警联动，
  实机需在洁净空气 / 标气下校准（`src/hardware/gas/mq5.cpp`）；载板 SW3 需合上且预热数分钟，
  未预热或未接时气体卡显示「无数据」；载板 v1 未贴比较器，PA2/GAS_DO 不用；
- **时钟是开机计时**（`k_uptime`），尚未接 RTC / 网络对时；
- **板间遥测需要物理接线**：F407 PD5/PD6 ↔ ESP32-CAM GPIO13/14（共地、460800 8N1），
  没接时 ESP32 日志显示 `收 0 帧`、后端 `/api/thermal/status` 一直 `hasFrame:false`，相机推流不受影响；
- **TF 卡 / SDIO 日志**未实现；
- 曾尝试 **SPI DMA** 与 **LVGL 双缓冲 + flush 线程**，因稳定性 / 内存问题已回退，
  当前为单缓冲同步 flush + 中断刷屏；
- 主线程栈必须 ≥12 KB（LVGL 建页 + 文案格式化）；栈溢出会触发 MPU MemManage 停机，
  此时屏上保留上一帧画面，容易误判为「没烧进去」。

---

## ESP32（ESP32-CAM 推流固件）

Ai-Thinker ESP32-CAM（经典 ESP32 + OV2640）的 **ESP-IDF** 工程，负责相机取像并把
JPEG 帧推给后端。这是架构里「本地设备的唯一 WiFi 出口」那一环。

> **为什么不用 Zephyr**：Zephyr 的摄像头驱动 `VIDEO_ESP32` 只支持 ESP32-S3 的
> `LCD_CAM` 外设，经典 ESP32 没有该外设，上游也没有 `esp32-camera` 的移植。

### 功能

- **网页配网**：固件不硬编码 Wi-Fi。首次上电自动开热点 `O431-CAM-xxxx`，手机连上后
  访问 `http://192.168.4.1` 填写 Wi-Fi 密码与后端地址，存入 NVS 后重启推流；想改配置时
  **快速连续上电 3 次**即可重新进配网。
- **上传**：WebSocket 长连接推 JPEG 帧（`ws://` 或 `wss://`）。抓帧与发送分为两个
  任务，深度 1 队列丢旧留新，并带自适应码率，避免慢网络下堆积延迟。
- **相机**：OV2640，QVGA 320×240，硬件 JPEG，`jpeg_quality = 12`。
- **遥测桥**：UART2（GPIO13 RX / GPIO14 TX，460800 8N1）收 F407 的统一帧，切帧 + 补会话号
  后发布到 MQTT（`<prefix>/<dev>/thermal|env`），主题/参数见 [`doc/MQTT通道.md`](doc/MQTT通道.md)。
- **指令**：订阅 `<prefix>/<dev>/cmd`（`reboot` / `ping`），回 `<prefix>/<dev>/ack`；
  LWT 保证掉线时 `status` 变 offline。
- **断线重连**：相机 WS 退避 1/2/4/8/16 秒；MQTT 由 esp-mqtt 自动重连（3 s）。

### 构建 / 烧录

```bash
source ./espidf-env.sh          # 激活 ESP-IDF v6.1

cd ESP32
idf.py set-target esp32
idf.py build
idf.py -p /dev/ttyUSB0 flash monitor
```

### 目录

```
ESP32/
├── CMakeLists.txt
├── sdkconfig.defaults        # 240MHz + PSRAM + TLS / 上行吞吐等配置
├── partitions.csv
├── dependencies.lock         # esp32-camera 2.1.7、esp_jpeg 1.3.1、espressif/mqtt 1.1.0
├── components/dns_server/    # captive portal 用的 DNS 重定向
└── main/
    ├── main.c                # 启动流程 / 相机 / 抓帧与发送任务
    ├── config_store.{c,h}    # 配置的 NVS 持久化（Wi-Fi、后端地址、上电计数）
    ├── prov.{c,h}            # SoftAP + DNS + HTTP 配网服务
    ├── prov_page.html        # 配网页面（EMBED_FILES 嵌进固件）
    ├── ws_client.{c,h}       # 极简 WebSocket 客户端（ws / wss，仅相机）
    ├── mqtt_uplink.{c,h}     # esp-mqtt：遥测上行 + 指令/回执
    └── uart_bridge.{c,h}     # UART2 收帧 → MQTT 发布
```

默认地址定义在 `main/config_store.h`：相机 `O431_DEFAULT_WS_URI`、MQTT `O431_DEFAULT_MQTT_HOST/PORT/PREFIX`，配网时可全部覆盖。

> **随 `.gitignore` 排除**：`build/`、`managed_components/`（按
> `idf_component.yml` 自动下载）、`sdkconfig`（由 `sdkconfig.defaults` 生成）、
> `eim_config.toml`（ESP-IDF 安装器生成，含本机绝对路径）。

> **安全提示**：默认上传 token 与后端 `O431_CAM_TOKEN` 的出厂默认值一致，仅供联调；
> 实际部署请在两端同时改成自定义值。

---

## 开发进度

| 模块 | 状态 |
|---|---|
| MQTT broker | 可用：仓库内 mosquitto 配置 + 启动脚本（`0.0.0.0:1884`），端到端已验证 |
| `O431_backend` | 可用：任务 CRUD、视频帧汇聚（HTTP + WebSocket）、**自动分段录像 + 转码**、热成像/环境解码与**按小时归档**、**气体/手动/跌倒事件 + 快照 + 片段保护**、**留存清理（1 天/7 天/长期）**、**设置持久化 + 下线补发**、**MQTT 订阅 + 指令下发**、**YOLO 检测桥 + 跌倒事件持久化** |
| `O431_frontend` | 可用：侧边栏四视图、实时视频 + 热成像伪彩叠加、YOLO 检测框与跌倒徽标、**后端事件历史（含快照）**、传感器/气体展示、录制控制与录像回放、**设备设置（体温阈值 / 亮度 / 主题 / 手动报警）**、浅色/深色主题 |
| `yolo` 检测服务 | 可用：跌倒 / 姿态双模型，HTTP `/infer`；跌倒事件经后端去抖后写入数据库；需单独启动并占用 GPU（`--device cpu` 可回退），检测阈值需按现场校准 |
| `STM32` 固件 | 可用：LVGL 仪表盘（浅色/深色主题、屏内按钮 + 三键）、ST7789V2 / FT6336 / AP3216C / MLX90642 / MQ-5 / 蜂鸣器六路自研 + AHT20（上游 sensor）+ **WS2812 状态灯**（上游 `led_strip`，绿/黄/红）、气体报警联动（本地、断网可用）、**USART2 下行指令 / ACK / 校时**、**可配置体温阈值/亮度/主题**、**手动报警**；TF 卡待补 |
| `ESP32` 固件 | 可用：网页配网（含 MQTT 五项）、相机 WS 推流、MQTT 遥测/指令、F407 帧解析、**STM32 下行转发 + ACK**、**NTP 校时下发**；需实机联调 |
