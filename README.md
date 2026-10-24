# O431 毕业设计

面向 **「本地设备 + 边缘服务器」** 架构的嵌入式热成像 / 视觉采集系统。

本地设备由 **STM32F407VET6** 主控与 **ESP32-CAM** 组成，负责热阵列采集、触摸屏交互、
相机取像与 WiFi 上行；边缘服务器（**泰山派 3M-RK3576**）运行本仓库的后端与前端，
完成帧汇聚、录像存储、热成像解码与浏览器实时预览。

---

## 系统架构

```
MLX90642 32x24 热阵列 ──I2C1──> STM32F407VET6 ──USART2──> ESP32-CAM ──WiFi──> 泰山派 3M-RK3576 ──> 云
AHT20 / AP3216C ───────┘        │ 2.0" 屏(SPI1)      (PD5/PD6)              (Drogon 后端 + Vue 前端)
                                └ 触摸(FT6336) / 背光 PWM
```

**主干数据流**：热阵列 → F407 → ESP32-CAM → RK3576 后端 → 浏览器 / 云。

**各节点挂载**：

- **STM32F407VET6**（主控）
  - `I2C1` ← MLX90642 热阵列（BCA 45°×35°）+ AHT20 温湿度
  - `SPI1` / `I2C` → 2.0″ 触摸屏（ST7789V2 + FT6336，POGO PIN）
  - `TIM10_CH1` → 背光 PWM（PB8）
  - `SDIO` → TF 卡（本地日志，规划中）
  - `USART2`（PD5/PD6）↔ ESP32-CAM UART0
- **ESP32-CAM**（本地设备的唯一 WiFi 出口）
  - OV2640 取像，硬件 JPEG，MJPEG / 抓拍，WebSocket 上行
  - 规划中：把 F407 的遥测帧（热成像 + 环境数据）一并转发给后端
- **泰山派 3M-RK3576**（边缘服务器）
  - `O431_backend`：帧汇聚、录像落盘、WebSocket 转发、遥测解码
  - `O431_frontend`：浏览器端任务管理与实时监控
  - Cloudflare Tunnel 对外暴露

**链路约束**：F407 不直接联网，与泰山派之间**没有任何物理连线**；两者分处同一局域网，
所有上行流量由 ESP32-CAM 承载。

**板间遥测链路**（已实现）：F407 每 400 ms 发一帧热成像（1549 字节）、每 500 ms 发一帧
环境数据（13 字节），ESP32-CAM 收到后校验并原样转发到后端的 `/api/telemetry/upload`。

| 信号 | F407 | ESP32-CAM | 说明 |
|---|---|---|---|
| F407 TX → ESP32 RX | PD5（USART2_TX） | GPIO13（UART2 RX） | 460800 8N1，必须共地 |
| F407 RX ← ESP32 TX | PD6（USART2_RX） | GPIO14（UART2 TX） | 只上行时可不接 |
| GND | GND | GND | 必须共地 |

帧格式在 [`shared/telemetry/telemetry_frame.h`](shared/telemetry/telemetry_frame.h)
统一维护（STM32 组帧、ESP32 转发、后端 `TelemetryFrame.h` 解析三处一致）。
主机端交叉校验：

```bash
g++ -std=c++17 -I shared/telemetry -I O431_backend/models \
    shared/telemetry/test_telemetry_frame.cc -o /tmp/tel_test && /tmp/tel_test
```

引脚分配详见 [`doc/STM32F407引脚分配.md`](doc/STM32F407引脚分配.md)（v3.1 定稿），
界面设计稿见 [`doc/pic/`](doc/pic)（[`index.html`](doc/pic/index.html) 是可交互的
HTML 版，[`preview.png`](doc/pic/preview.png) 是 320×240 预览图）。

---

## 仓库结构

```
.
├── O431_backend/     Drogon + SQLite 边缘服务器后端（含遥测解码）
├── O431_frontend/    Vue 3 + Vite 浏览器前端（任务管理 + 相机预览）
├── STM32/            Zephyr 应用：F407 主控固件（LVGL 仪表盘 + 传感器驱动）
├── ESP32/            ESP-IDF 应用：ESP32-CAM 推流固件
├── shared/           设备与后端共用的二进制协议定义（统一帧格式）
├── doc/              硬件与设计文档
│   ├── STM32F407引脚分配.md
│   ├── pic/          屏幕 UI 设计稿（HTML + 预览图）
│   └── MLX90642-Datasheet-Melexis.pdf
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
| 后端 | `cd O431_backend && cmake -B build -S . && cmake --build build -j` | `./build/O431_backend`（:5555） |
| 前端 | `cd O431_frontend && npm i && npm run dev` | http://localhost:5173 |
| STM32 | `source ./zephyr-env.sh && cd STM32 && west build -b skystar_stm32f407vet6 && west flash` | 屏上仪表盘 |
| ESP32 | `source ./espidf-env.sh && cd ESP32 && idf.py build && idf.py -p /dev/ttyUSB0 flash monitor` | 相机推流 |

---

## O431_backend

Drogon + SQLite 后端。既提供任务管理 REST CRUD，也承担相机帧汇聚、录像落盘、
热成像遥测解码与 WebSocket 实时转发。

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
| POST | `/api/recordings/start` | 开始录制，body 可选 `{"name":"..."}` |
| POST | `/api/recordings/stop` | 停止录制 |
| GET | `/api/recordings` | 录像列表 |
| GET | `/api/recordings/{id}` | 单个录像信息 |
| GET | `/api/recordings/{id}/video` | 录像文件（支持 Range 分段请求） |
| DELETE | `/api/recordings/{id}` | 删除录像 |

**热成像遥测**

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/api/thermal/latest` | 最新一帧（原样返回统一帧格式，含 12 字节头） |
| GET | `/api/thermal/status` | 在线 / fps / 会话 ID / 最新环境数据 |

**示例**：`/api/hello`、`/api/echo?name=x`、`/api/health`。

### WebSocket 接口

| 路径 | 角色 | 说明 |
|---|---|---|
| `/api/camera/upload?token=xxx` | ESP32 上传端 | 推送二进制 JPEG 帧 |
| `/api/camera/live` | 浏览器订阅端 | 实时接收每一帧 |
| `/api/telemetry/upload?token=xxx` | 设备遥测上传端 | 推送统一帧（热成像 / 环境数据） |
| `/api/telemetry/live` | 浏览器订阅端 | 实时接收热成像与环境帧 |

长连接把「每帧一个 RTT」消掉，帧率不再被网络延迟限制。上传端按 token 校验，
校验失败直接 `shutdown` 连接。遥测与相机复用同一个 `O431_CAM_TOKEN`。

### 遥测统一帧格式

设备 → 后端的所有数据（视频 / 热成像 / 环境）共用一套头，便于前端按时间戳把
热成像与视频配对融合。定义见 [`models/TelemetryFrame.h`](O431_backend/models/TelemetryFrame.h)：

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
- **环境负载**：12 字节，AHT20 温湿度 / 气体浓度 / 蜂鸣器状态（见 `ThermalService`）。
- **为什么带会话 ID**：设备时间戳是开机计时，重启会归零；没有会话 ID 时后端缓冲里
  重启前后的帧会按时间戳错配。

后端只保留「最新一帧」供首次加载与状态查询，实时流直接转发给浏览器、不排队
（热成像可丢数据，积压只会让画面越来越旧）。

### 设备模拟器

设备侧串口→WiFi 转发尚未接通，联调时用模拟器灌数据：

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
| `O431_RECORDINGS_DIR` | `./recordings` | 录像目录 |
| `O431_CAM_TOKEN` | `o431-cam-token` | 相机 / 遥测上传鉴权 token |
| `O431_FFMPEG` | `ffmpeg` | ffmpeg 可执行文件路径 |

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
frame_count / fps / size_bytes / duration_ms / created_at）。录制产物先落 `.mjpeg`，
停止时调 ffmpeg 转 H.264 `.mp4`；**转码失败则保留 `.mjpeg` 作为兜底**。

---

## O431_frontend

Vue 3 + Vite + TypeScript。单页应用，顶部可在「任务管理」与「摄像头监控」两个视图间切换。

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

开发服务器把 `/api` 反代到 `http://127.0.0.1:5555`，并开启 `ws: true` 以转发
`/api/camera/live`、`/api/telemetry/live` 的 WebSocket，因此前端无需处理跨域。
`vite.config.ts` 的 `allowedHosts` 含 `.o431.dpdns.org`，便于经隧道访问。

| 组件 | 职责 |
|---|---|
| `CameraPage.vue` | 相机预览页：状态、录制控制、录像列表 |
| `MjpegPlayer.vue` | MJPEG / WebSocket 帧渲染 |
| `TaskForm.vue` / `TaskItem.vue` | 任务增删改 |

热成像渲染（Canvas + 调色板 + 与视频按时间戳融合）仍在开发中。

---

## STM32（Zephyr 应用）

C++17 Zephyr 应用：F407 主控固件，LVGL v9 仪表盘 + 5 路传感器驱动，界面按
[`doc/pic/index.html`](doc/pic/index.html) 的设计稿实现（320×240 横屏）。

### 驱动一览

| 模块 | 总线 / 外设 | 说明 |
|---|---|---|
| [`src/hardware/st7789v2`](STM32/src/hardware/st7789v2) | SPI1 + TIM10_CH1 | 2.0″ ST7789V2；横屏 320×240（MADCTL `0xA0`）；背光 PWM 10 kHz、低电平点亮 |
| [`src/hardware/ft6336`](STM32/src/hardware/ft6336) | 软件 I2C + INT | FT6336 触摸，寄存器级读写，坐标映射在驱动内，并创建 LVGL indev |
| [`src/hardware/ap3216`](STM32/src/hardware/ap3216) | 软件 I2C | AP3216C 环境光 / 接近 / 红外（0x1E） |
| [`src/hardware/aht20`](STM32/src/hardware/aht20) | I2C1 | AHT20 温湿度（0x38，两拍测量 + CRC-8 校验） |
| [`src/hardware/mlx90642`](STM32/src/hardware/mlx90642) | I2C1 | MLX90642 32×24 热阵列（0x66；SA 接地时 0x33），16 位块读，独立采样线程 |
| [`src/ui`](STM32/src/ui) | — | 仪表盘页面 + 子集中文字体 |
| [`src/telemetry`](STM32/src/telemetry) | USART2（PD5/PD6） | 板间遥测：热成像帧在 MLX 线程发、环境帧在 uiTick 发 |

### 界面

320×240 横屏仪表盘，布局对应设计稿：

- 顶栏：品牌图标 + 「环境监测 / ENV MONITOR」、时钟、在线状态、**配色切换按钮**；
- 气温卡（大号数字 + 舒适/偏冷/偏热胶囊 + 今日区间 + 迷你趋势曲线）；
- 湿度 / 光照两张小卡（底部 2px 进度条）；
- 体温初检（热阵列最热像素，状态胶囊 + 参考区间）；
- 气体报警（MQ-2 未接入时显示「无数据」）。

**浅色 / 深色两套主题**可随时切换，两种入口等价：屏右上角按钮，或板载按键 **KEY1 = PA0**
（30 ms 轮询 + 消抖）。切换方式：换调色板指针 → 清页面 → 按新配色重建（30 ms 内生效）。

中文用 **lv_font_conv + Noto Sans SC** 生成子集字体（12 px / 20 px，仅含页面用字，
共约 13 KB；相比 LVGL 自带全量 CJK 字体省约 290 KB）。

### 运行结构

| 任务 | 触发 | 周期 | 说明 |
|---|---|---|---|
| LVGL 主循环 | `while` + `k_msleep(10)` | 10 ms | 所有 LVGL 调用都在主线程（LVGL 非线程安全） |
| `uiTick` | LVGL timer | 500 ms | 读光感、组数据、刷新仪表盘、心跳 LED |
| `climateTick` | LVGL timer | 250 ms | AHT20 两拍（触发 / 读交替，不阻塞） |
| `keyTick` | LVGL timer | 30 ms | KEY1 轮询 + 消抖 |
| `themeTimerCb` | LVGL timer | 30 ms | 消费主题切换请求 |
| MLX 采样 | 独立线程（prio 5，3 KB 栈） | ~400 ms | 读 1.5 KB 帧、算统计、互斥量快照 |

应用层是「**单线程 LVGL + 定时轮询**」：中断只做搬运（SPI 刷屏、硬件 I2C 传输），
业务逻辑全部在线程 / 定时器里。

遥测发送时机：热成像帧在 MLX 采样线程里发（一帧约 34 ms，UI 线程优先级更高不受影响），
环境帧在 `uiTick` 里发（13 字节，可忽略）。对端不在线时发送失败只丢帧，不影响本机功能。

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
| 引脚 / 屏幕方向（MADCTL）/ 背光极性 / KEY1 | [`STM32/boards/skystar_stm32f407vet6.overlay`](STM32/boards/skystar_stm32f407vet6.overlay) |
| 背光默认亮度（0~100） | [`st7789.h`](STM32/src/hardware/st7789v2/st7789.h) 的 `kDefaultBrightness` |
| 主题配色 | [`dashboard.cpp`](STM32/src/ui/dashboard.cpp) 的 `kLightPalette` / `kDarkPalette` |
| 触摸坐标映射 | [`ft6336.h`](STM32/src/hardware/ft6336/ft6336.h) 的 `Mapping` |
| 主线程栈 / LVGL 对象池 / 渲染缓冲 | [`STM32/prj.conf`](STM32/prj.conf) |

**屏幕方向**：四个旋转角度对应 `mdac = 0x00 / 0x60 / 0xC0 / 0xA0`（0°/90°/180°/270°），
横屏用 `0x60` 或 `0xA0`（两者相差 180°）；注意 `0xE0` 是**镜像**，不是旋转。

### 已知限制 / TODO

- **MQ-2 气体传感器未接入** → 气体卡显示「无数据」；
- **时钟是开机计时**（`k_uptime`），尚未接 RTC / 网络对时；
- **板间遥测需要物理接线**：F407 PD5/PD6 ↔ ESP32-CAM GPIO13/14（共地、460800 8N1），
  没接时遥测通道空转（日志里能看到连接/收发统计），相机推流不受影响；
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
- **遥测桥**：UART2（GPIO13 RX / GPIO14 TX，460800 8N1）收 F407 的统一帧，校验后
  转发到后端的 `/api/telemetry/upload`；遥测通道地址由相机通道地址换路径推导
  （`/api/camera/upload` → `/api/telemetry/upload`，token 沿用），会话号由网关维护
  （检测到 F407 时间戳回跳就自增）。独立 WebSocket 连接 + 独立退避，不影响相机帧。
- **断线重连**：退避 1 / 2 / 4 / 8 / 16 秒循环。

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
├── dependencies.lock         # esp32-camera 2.1.7、esp_jpeg 1.3.1
├── components/dns_server/    # captive portal 用的 DNS 重定向
└── main/
    ├── main.c                # 启动流程 / 相机 / 抓帧与发送任务
    ├── config_store.{c,h}    # 配置的 NVS 持久化（Wi-Fi、后端地址、上电计数）
    ├── prov.{c,h}            # SoftAP + DNS + HTTP 配网服务
    ├── prov_page.html        # 配网页面（EMBED_FILES 嵌进固件）
    ├── ws_client.{c,h}       # 极简 WebSocket 客户端（ws / wss）
    └── uart_bridge.{c,h}     # F407 → ESP32 → 后端 的遥测桥
```

默认后端地址定义在 `main/config_store.h` 的 `O431_DEFAULT_WS_URI`，配网时可在网页里覆盖。

> **随 `.gitignore` 排除**：`build/`、`managed_components/`（按
> `idf_component.yml` 自动下载）、`sdkconfig`（由 `sdkconfig.defaults` 生成）、
> `eim_config.toml`（ESP-IDF 安装器生成，含本机绝对路径）。

> **安全提示**：默认上传 token 与后端 `O431_CAM_TOKEN` 的出厂默认值一致，仅供联调；
> 实际部署请在两端同时改成自定义值。

---

## 开发进度

| 模块 | 状态 |
|---|---|
| `O431_backend` | 可用：任务 CRUD、视频帧汇聚（HTTP + WebSocket）、录像落盘与转码、热成像 / 环境遥测解码与转发 |
| `O431_frontend` | 可用：任务管理、相机实时预览与录制控制；热成像渲染进行中 |
| `STM32` 固件 | 可用：LVGL 仪表盘（浅色/深色主题、屏内按钮 + KEY1 切换）、ST7789V2 / FT6336 / AP3216C / AHT20 / MLX90642 五路驱动、USART2 板间遥测上行；TF 卡待补 |
| `ESP32` 推流固件 | 可用：网页配网、WebSocket 推流、自适应码率与断线重连、F407 遥测帧转发 |
