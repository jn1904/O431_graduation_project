# O431_backend

Drogon + SQLite 边缘服务。承担四件事：

1. **任务管理** REST CRUD；
2. **相机帧汇聚**：HTTP / WebSocket 收帧，落盘录像（转 H.264 mp4），WebSocket 实时转发；
3. **遥测解码**：热成像（32×24 int16）+ 环境数据，内存保留最新一帧；
4. **MQTT 通道**：订阅 broker 上的遥测帧、把指令下发给设备（见 [`doc/MQTT通道.md`](../doc/MQTT通道.md)）。

---

## 构建 / 运行

依赖：

| 依赖 | 说明 |
|---|---|
| Drogon（`find_package(Drogon CONFIG REQUIRED)`） | C++17 起，检测到 `<coroutine>` 时用 C++20 |
| SQLite3 | 随 Drogon 一起链接；数据文件默认 `./tasks.db` |
| **libmosquitto**（可选） | 有则启用 MQTT 通道，没有只告警、HTTP/WS 不受影响 |
| **ffmpeg**（运行期） | 录像停止时把 `.mjpeg` 转成 `.mp4`；失败则保留 `.mjpeg` |

```bash
# 可选：没有 libmosquitto 也能编，只是没有 MQTT
sudo apt install libmosquitto-dev

cd O431_backend
cmake -B build -S .
cmake --build build -j
./build/O431_backend              # 监听 0.0.0.0:5555
```

启动时自动 `CREATE TABLE IF NOT EXISTS`，并创建录像目录。

## 环境变量

| 变量 | 默认值 | 说明 |
|---|---|---|
| `O431_PORT` | `5555` | HTTP / WebSocket 监听端口 |
| `O431_DB` | `./tasks.db` | SQLite 文件 |
| `O431_RECORDINGS_DIR` | `./recordings` | 录像目录 |
| `O431_CAM_TOKEN` | `o431-cam-token` | 相机 / 遥测上传鉴权（URL 或 `X-Auth-Token`） |
| `O431_FFMPEG` | `ffmpeg` | ffmpeg 路径 |
| `O431_MQTT_HOST` | `127.0.0.1` | MQTT broker 地址 |
| `O431_MQTT_PORT` | `1884` | MQTT broker 端口 |
| `O431_MQTT_USER` / `O431_MQTT_PASS` | 空 | MQTT 认证（空 = 匿名） |
| `O431_MQTT_PREFIX` | `o431` | 主题前缀，形如 `<prefix>/<dev>/thermal` |
| `O431_MQTT_VIDEO` | `0` | 置 1 时同时订阅视频主题 |
| `O431_MQTT_CLIENT_ID` | `o431-backend` | MQTT client id |

## REST 接口

**任务**

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/api/tasks` | 列表，`?done=true|false` 过滤 |
| GET | `/api/tasks/{id}` | 单个 |
| POST | `/api/tasks` | `{"title":"...","description":"..."}` |
| PUT | `/api/tasks/{id}` | 全量更新 `{"title","description","done"}` |
| DELETE | `/api/tasks/{id}` | 删除 |

**相机 / 录像**

| 方法 | 路径 | 说明 |
|---|---|---|
| POST | `/api/camera/frame` | 上传一帧 JPEG（`X-Auth-Token`） |
| GET | `/api/camera/latest` | 最新一帧 JPEG |
| GET | `/api/camera/status` | 在线 / fps / 录制状态 / 设备时间戳 |
| POST | `/api/recordings/start` | 开始录制，body 可选 `{"name":"..."}` |
| POST | `/api/recordings/stop` | 停止（转码 + 入库） |
| GET | `/api/recordings` | 列表 |
| GET | `/api/recordings/{id}` | 详情 |
| GET | `/api/recordings/{id}/video` | 下载（支持 Range） |
| DELETE | `/api/recordings/{id}` | 删除 |

**热成像 / 遥测**

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/api/thermal/latest` | 最新热成像帧（统一帧二进制，含 12 B 头） |
| GET | `/api/thermal/status` | 在线 / fps / 会话 ID / 最新环境数据 |
| GET | `/api/telemetry/status` | 同上（历史路径，保留兼容） |

**设备指令（走 MQTT）**

| 方法 | 路径 | 说明 |
|---|---|---|
| POST | `/api/device/cmd` | `{"device":"3f2a1c","cmd":"ping"}` → 发布到 `<prefix>/<dev>/cmd` |
| GET | `/api/device/status` | MQTT 连接状态 + 最近一次 status / ack |

**其它**：`/api/hello`、`/api/echo?name=x`、`/api/health`。
出错统一返回 `{"error":"..."}` + 对应状态码。

## WebSocket 接口

| 路径 | 角色 | 说明 |
|---|---|---|
| `/api/camera/upload?token=xxx` | 设备上传 | 二进制 JPEG（新固件带统一帧头，旧固件裸 JPEG 也兼容） |
| `/api/camera/live` | 浏览器订阅 | 实时帧 |
| `/api/telemetry/upload?token=xxx` | 设备上传（兼容保留） | 统一帧；**设备已改走 MQTT**，接口留着给调试/旧固件 |
| `/api/telemetry/live` | 浏览器订阅 | 热成像 + 环境帧（MQTT 收到的帧也会广播到这里） |

直播观众登记在 [`models/LiveHub.{h,cc}`](models/LiveHub.h)（camera / telemetry 各一份），
WS 上传和 MQTT 订阅共用同一份登记表，所以**设备侧换传输方式对浏览器透明**。

## MQTT 通道

- 订阅：`<prefix>/+/thermal`（QoS0）、`/env`（QoS1）、`/status`、`/ack`，可选 `/video`；
- 发布：`<prefix>/<dev>/cmd`（由 `POST /api/device/cmd` 触发）；
- 实现：[`models/MqttSubscriber.{h,cc}`](models/MqttSubscriber.cc)（libmosquitto，后台线程 + 退避重连）；
- broker 部署与主题表见 [`doc/MQTT通道.md`](../doc/MQTT通道.md)、[`deploy/mqtt/`](deploy/mqtt)。

## 存储

| 数据 | 位置 | 持久化 |
|---|---|---|
| 任务 | SQLite `tasks` | ✅ |
| 录像元数据 | SQLite `recordings` | ✅ |
| 录像文件 | `$O431_RECORDINGS_DIR/rec_<ts>.mp4`（转码失败保留 `.mjpeg`） | ✅ |
| 最新相机帧 | 内存 | ❌ |
| 热成像帧 / 环境数据 | 内存（`ThermalService`） | ❌ |
| MQTT 最近 status / ack | 内存 | ❌ |

## 目录结构

```
O431_backend/
├── main.cc                     # 注册 DB、建表、CORS、启动 MQTT 订阅、监听
├── controllers/
│   ├── ApiController.{h,cc}        # hello / echo / health
│   ├── TaskController.{h,cc}       # 任务 CRUD
│   ├── CameraController.{h,cc}     # 相机 / 录像 REST
│   ├── CameraWsController.{h,cc}   # 相机 WebSocket
│   ├── ThermalController.{h,cc}    # 热成像 REST
│   ├── ThermalWsController.{h,cc}  # 遥测 WebSocket
│   └── DeviceController.{h,cc}     # 设备指令 / MQTT 状态
├── models/
│   ├── CameraService.{h,cc}        # 帧缓冲、fps、录制
│   ├── ThermalService.{h,cc}       # 热成像 / 环境解码与缓存
│   ├── LiveHub.{h,cc}              # 直播间观众登记（WS + MQTT 共用）
│   ├── MqttSubscriber.{h,cc}       # MQTT 订阅 / 指令发布
│   ├── TelemetryFrame.h            # 统一帧解析
│   ├── Task*.{h,cc}                # 任务模型 / 仓储
│   └── Recording*.{h,cc}           # 录像模型 / 仓储
├── deploy/mqtt/                # 开发用 broker 配置 + 启动脚本
├── tools/sim_device.py         # 设备模拟器（热成像 / 环境 / 视频）
├── test/                       # 单元测试脚手架
└── config.json                 # Drogon 配置
```

## 验证

```bash
# 帧格式三端一致（主机上跑，不需要硬件）
g++ -std=c++17 -I shared/telemetry -I O431_backend/models \
    shared/telemetry/test_telemetry_frame.cc -o /tmp/tel_test && /tmp/tel_test

# MQTT 全链路（broker + 后端已启动）
curl -s localhost:5555/api/device/status
curl -s -X POST localhost:5555/api/device/cmd -H 'Content-Type: application/json' \
     -d '{"device":"3f2a1c","cmd":"ping"}'
```

## 已知限制

- `/api/recordings/stop` 里的 ffmpeg 转码是**同步阻塞**的（`posix_spawnp` + `waitpid`），
  长录像会卡住 IO 线程；
- 热成像 / 环境数据只有「最新一帧」，重启即丢，没有历史落盘；
- WebSocket 广播没有背压控制，慢客户端靠 TCP 窗口自身限流；
- `test/` 目前只有脚手架，没有实际用例；
- 上传 token 是单一静态值（相机 / 遥测共用）。
