# O431 毕业设计

面向 **「本地设备 + 边缘服务器」** 架构的嵌入式热成像 / 视觉采集系统。

本地设备由 **STM32F407VET6** 主控与 **ESP32-CAM** 组成，负责热阵列采集、触摸屏交互、
相机取像与 WiFi 上行；边缘服务器（**泰山派 3M-RK3576**）运行本仓库的后端与前端，
完成帧汇聚、录像存储与浏览器实时预览。

---

## 系统架构

```
MLX90642 热阵列 --I2C1--> STM32F407VET6 --USART2--> ESP32-CAM --WiFi--> 泰山派 3M-RK3576 --> 云
                                                    (PD5/PD6)           (Drogon 后端 + Vue 前端)
```

**主干数据流**：热阵列 → F407 → ESP32-CAM → RK3576 后端 → 浏览器 / 云。

**各节点挂载**：

- **STM32F407VET6**（主控）
  - `I2C1` ← MLX90642 热阵列（BCA 45°×35°）
  - `SPI1` / `I2C2` → 2.0″ 触摸屏（ST7789V2 + FT6336，POGO PIN）
  - `SDIO` → TF 卡（本地日志）
  - `USART2`（PD5/PD6）↔ ESP32-CAM UART0
- **ESP32-CAM**（本地设备的唯一 WiFi 出口）
  - 上行：F407 遥测 JSON + 热帧（约 6 KB/s）
  - 上行：OV2640 取像，硬件 JPEG，MJPEG / 抓拍
- **泰山派 3M-RK3576**（边缘服务器）
  - `O431_backend`：帧汇聚、录像落盘、WebSocket 转发
  - `O431_frontend`：浏览器端任务管理与实时监控
  - Cloudflare Tunnel 对外暴露

**链路约束**：F407 不直接联网，与泰山派之间**没有任何物理连线**；两者分处同一局域网，
所有上行流量由 ESP32-CAM 承载。

引脚分配详见 [`doc/STM32F407引脚分配.md`](doc/STM32F407引脚分配.md)（v3.1 定稿）。

---

## 仓库结构

```
.
├── O431_backend/     Drogon + SQLite 边缘服务器后端
├── O431_frontend/    Vue 3 + Vite 浏览器前端（任务管理 + 相机预览）
├── STM32/            Zephyr 应用：F407 主控固件
├── ESP32/            Zephyr 应用：ESP32 侧固件
├── ESP32_IDF/        ESP-IDF 应用：ESP32-CAM 推流固件
├── doc/              硬件设计文档（引脚分配等）
├── .tools/           本地 Zephyr 工具链补丁
├── zephyr-env.sh     Zephyr / west 环境脚本
└── espidf-env.sh     ESP-IDF 环境脚本
```

### 本仓库**不含**以下内容

| 内容 | 原因 | 位置 |
|---|---|---|
| `O431_zephyr_skystar_stm32f407/` | Zephyr 板级 module，独立仓库维护 | [jn1904/O431_zephyr_skystar_stm32f407](https://github.com/jn1904/O431_zephyr_skystar_stm32f407) |

> `STM32/` 与 `ESP32/` 两个 Zephyr 应用依赖上述板级 module，构建前需先把它放进
> west workspace。

---

## O431_backend

Drogon + SQLite 后端。既提供任务管理 REST CRUD，也承担相机帧汇聚、录像落盘与
WebSocket 实时转发。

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
| GET | `/api/tasks` | 列出任务（`?done=true\|false` 过滤） |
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

**示例**

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/api/hello` | 示例接口 |
| GET | `/api/echo?name=x` | 回显 |
| GET | `/api/health` | 健康检查 |

### WebSocket 接口

| 路径 | 角色 | 说明 |
|---|---|---|
| `/api/camera/upload?token=xxx` | ESP32 上传端 | 推送二进制 JPEG 帧，发完不等回包 |
| `/api/camera/live` | 浏览器订阅端 | 实时接收每一帧 |

长连接把「每帧一个 RTT」消掉，帧率不再被网络延迟限制。上传端按 token 校验，
校验失败直接 `shutdown` 连接。

### 环境变量

| 变量 | 默认值 | 说明 |
|---|---|---|
| `O431_PORT` | `5555` | HTTP / WebSocket 监听端口 |
| `O431_DB` | `./tasks.db` | SQLite 数据库文件路径 |
| `O431_RECORDINGS_DIR` | `./recordings` | 录像目录 |
| `O431_CAM_TOKEN` | `o431-cam-token` | 相机上传鉴权 token |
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

录像元数据由 `RecordingRepository` 单独建表：

```sql
CREATE TABLE recordings (
  id          INTEGER PRIMARY KEY AUTOINCREMENT,
  name        TEXT NOT NULL,
  file        TEXT NOT NULL,
  frame_count INTEGER NOT NULL DEFAULT 0,
  fps         INTEGER NOT NULL DEFAULT 30,
  size_bytes  INTEGER NOT NULL DEFAULT 0,
  duration_ms INTEGER NOT NULL DEFAULT 0,
  created_at  TEXT NOT NULL DEFAULT (datetime('now','localtime'))
);
```

录制产物先落 `.mjpeg`，停止时调 ffmpeg 转 H.264 `.mp4`；**转码失败则保留
`.mjpeg` 作为兜底**。

---

## O431_frontend

Vue 3 + Vite + TypeScript。单页应用，顶部可在「任务管理」与「摄像头监控」两个视图间切换。

### 开发 / 构建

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
`/api/camera/live` 的 WebSocket，因此前端无需处理跨域。
`vite.config.ts` 的 `allowedHosts` 含 `.o431.dpdns.org`，便于经隧道访问。

### 主要组件

| 组件 | 行数 | 职责 |
|---|---|---|
| `CameraPage.vue` | 437 | 相机预览页：状态、录制控制、录像列表 |
| `MjpegPlayer.vue` | 232 | MJPEG / WebSocket 帧渲染 |
| `TaskForm.vue` / `TaskItem.vue` | 58 / 147 | 任务增删改 |
| `HelloWorld.vue` 等 | — | Vite 脚手架残留模板 |

---

## STM32 / ESP32（Zephyr 应用）

两个 C++17 Zephyr 应用工程。

> **当前为脚手架阶段。** `STM32/src/hardware/ap3216/` 已实现环境光/接近传感器驱动；
> `mlx90640/`（热阵列）与 `st7789v2/`（屏显）目前是**空文件占位**，两个 `main.cpp`
> 也仍是桩代码，尚未接上 `doc/` 中描述的完整链路。

### 构建

先准备 Zephyr / west 环境（脚本会自动查找 `ZEPHYR_BASE` 与 `west`，
并设置本地补丁所需的环境变量）：

```bash
source ./zephyr-env.sh

cd STM32
west build -p always -b skystar_stm32f407vet6
west flash
```

`STM32/boards/skystar_stm32f407vet6.overlay` 提供板级外设覆盖。可用目标板由
[板级 module](https://github.com/jn1904/O431_zephyr_skystar_stm32f407) 定义：

- `skystar_stm32f407` —— 天空星核心板 + 立创筑基学习板底板
- `skystar_stm32f407vet6` —— 仅天空星核心板

关于 `.tools/zephyr_patch`：本机 Zephyr 安装是只读的，且
`modules/hal/st/zephyr/module.yml` 为 0 字节，会导致 `west boards` 与首次
`west build` 报 `Malformed module YAML file`。该目录下的 `sitecustomize.py` 是一个
**仅在 `O431_FIX_HAL_ST=1` 时生效**的 shim，透明替换这一个文件的读取内容；
真实文件非空时自动失效，因此在正常可写 checkout 上无副作用。`zephyr-env.sh`
负责打开这个开关。

`espidf-env.sh` 用于激活 ESP-IDF v6.1 工具链，供下面的 `ESP32_IDF/` 工程使用。

---

## ESP32_IDF（ESP32-CAM 推流固件）

Ai-Thinker ESP32-CAM（经典 ESP32 + OV2640）的 **ESP-IDF** 工程，负责相机取像并把
JPEG 帧推给后端。这是 `doc/` 架构里「本地设备的唯一 WiFi 出口」那一环。

> **为什么不用 Zephyr**：Zephyr 的摄像头驱动 `VIDEO_ESP32` 只支持 ESP32-S3 的
> `LCD_CAM` 外设，经典 ESP32 没有该外设，上游也没有 `esp32-camera` 的移植。

### 功能

- **网页配网**：固件不硬编码任何 Wi-Fi。首次上电自动开热点 `O431-CAM-xxxx`，
  手机连上后访问 `http://192.168.4.1` 填写 Wi-Fi 密码与后端地址，存入 NVS 后重启推流；
  想改配置时**快速连续上电 3 次**即可重新进配网。
- **上传**：WebSocket 长连接推 JPEG 帧（`ws://` 或 `wss://`）。抓帧与发送分为两个任务，
  深度 1 队列丢旧留新，并带自适应码率，避免慢网络下堆积延迟。
- **相机**：OV2640，QVGA 320×240，硬件 JPEG，`jpeg_quality = 12`。
- **断线重连**：退避 1 / 2 / 4 / 8 / 16 秒循环。

### 构建 / 烧录

```bash
source ./espidf-env.sh          # 激活 ESP-IDF v6.1

cd ESP32_IDF
idf.py set-target esp32
idf.py build
idf.py -p /dev/ttyUSB0 flash monitor
```

### 目录

```
ESP32_IDF/
├── CMakeLists.txt
├── sdkconfig.defaults        # 240MHz + PSRAM + TLS / 上行吞吐等配置
├── partitions.csv
├── dependencies.lock         # esp32-camera 2.1.7、esp_jpeg 1.3.1
├── components/dns_server/    # captive portal 用的 DNS 重定向
└── main/
    ├── CMakeLists.txt
    ├── idf_component.yml     # 声明 espressif/esp32-camera 依赖
    ├── main.c                # 启动流程 / 相机 / 抓帧与发送任务
    ├── config_store.{c,h}    # 配置的 NVS 持久化（Wi-Fi、后端地址、上电计数）
    ├── prov.{c,h}            # SoftAP + DNS + HTTP 配网服务
    ├── prov_page.html        # 配网页面（EMBED_FILES 嵌进固件）
    └── ws_client.{c,h}       # 极简 WebSocket 客户端（ws / wss）
```

默认后端地址定义在 `main/config_store.h` 的 `O431_DEFAULT_WS_URI`，配网时可在网页里覆盖。

> **随 `.gitignore` 排除**：`build/`、`managed_components/`（按 `idf_component.yml`
> 自动下载）、`sdkconfig`（由 `sdkconfig.defaults` 生成）、`eim_config.toml`
> （ESP-IDF 安装器生成，含本机绝对路径）。

> **安全提示**：默认上传 token 与后端 `O431_CAM_TOKEN` 的出厂默认值一致，仅供联调；
> 实际部署请在两端同时改成自定义值。

---

## 开发进度

| 模块 | 状态 |
|---|---|
| `O431_backend` | 可用：任务 CRUD、帧汇聚（HTTP + WebSocket）、录像落盘与转码 |
| `O431_frontend` | 可用：任务管理、相机实时预览与录制控制 |
| `STM32` 固件 | 脚手架：AP3216C 驱动完成，热阵列 / 屏显驱动与应用逻辑待补 |
| `ESP32` 固件 | 脚手架：仅 `printk` 冒烟 |
| `ESP32_IDF` 推流固件 | 可用：网页配网、WebSocket 推流、自适应码率与断线重连 |

---

## 许可证

[GPL-3.0](LICENSE)
