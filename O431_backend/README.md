# O431_backend

Drogon + SQLite 边缘服务。承担四件事：

1. **任务管理** REST CRUD；
2. **相机帧汇聚**：HTTP / WebSocket 收帧，**自动分段录像**（转 H.264 mp4），WebSocket 实时转发；
3. **遥测解码与归档**：热成像（32×24 int16）+ 环境数据，内存保留最新一帧，同时按小时落盘；
4. **报警事件**：从环境帧的 `buzzer` 位检测气体报警，保存事件 + 快照，并 pin 住前后录像分段；
5. **留存清理**：普通录像 1 天、遥测 7 天、报警长期保留，带磁盘余量兜底；
6. **MQTT 通道**：订阅 broker 上的遥测帧、把指令下发给设备（见 [`doc/MQTT通道.md`](../doc/MQTT通道.md)）。

---

## 构建 / 运行

依赖：

| 依赖 | 说明 |
|---|---|
| Drogon（`find_package(Drogon CONFIG REQUIRED)`） | C++17 起，检测到 `<coroutine>` 时用 C++20；**必须带 SQLite 后端**（`BUILD_SQLITE=ON` 且能找到 `sqlite3.h`） |
| SQLite3 | 随 Drogon 一起链接；数据文件默认 `./tasks.db`。运行期 `No database is supported by drogon` 就是 Drogon 编译时没找到 `sqlite3.h` |
| **libsqlite3-dev** | 编译 Drogon 时需要（`sudo apt install libsqlite3-dev`） |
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
| `O431_RECORDINGS_DIR` | `./recordings` | 录像目录（报警快照在 `<dir>/events/`） |
| `O431_DATA_DIR` | `./data` | 热成像 / 环境归档目录 |
| `O431_VIDEO_RETENTION_HOURS` | `24` | 普通录像保留小时数 |
| `O431_TELEMETRY_RETENTION_DAYS` | `7` | 热成像 / 环境归档保留天数 |
| `O431_ALARM_RETENTION_DAYS` | `0` | 报警事件保留天数，`0` = 永久 |
| `O431_ALARM_QUOTA_GB` | `0` | 报警片段总配额（GB，`0` = 不限） |
| `O431_DISK_MIN_FREE_PCT` | `10` | 磁盘最低剩余百分比，低于它先删最旧普通录像/事件 |
| `O431_RECORDING_SEGMENT_SEC` | `600` | 自动录像分段秒数（最小 30） |
| `O431_RECORD_AUTO` | `1` | 启动后自动分段录像 |
| `O431_ALARM_PRE_SEC` / `O431_ALARM_POST_SEC` | `30` / `60` | 报警前后保护的录像窗口 |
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
| POST | `/api/recordings/start` | 开始/恢复自动分段录像，body 可选 `{"name":"..."}` |
| POST | `/api/recordings/stop` | 停止当前分段（同步转码 + 入库） |
| GET | `/api/recordings` | 分段列表（`kind=video|alarm`、`pinned`、`eventId`、起止时间） |
| GET | `/api/recordings/{id}` | 详情 |
| GET | `/api/recordings/{id}/video` | 下载（支持 Range） |
| DELETE | `/api/recordings/{id}` | 删除 |

**热成像 / 遥测**

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/api/thermal/latest` | 最新热成像帧（统一帧二进制，含 12 B 头） |
| GET | `/api/thermal/status` | 在线 / fps / 会话 ID / 最新环境数据 |
| GET | `/api/telemetry/status` | 同上（历史路径，保留兼容） |

**存储 / 报警事件**

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/api/storage/status` | 留存策略、磁盘余量、上次清理统计、遥测计数 |
| GET | `/api/events?limit=200&type=fall\|gas` | 报警事件列表（可按类型过滤） |
| GET | `/api/events/{id}` | 单个事件（`detail` 里含跌倒检测框/置信度） |
| GET | `/api/events/{id}/snapshot` | 报警瞬间的相机 JPEG |
| GET | `/api/events/{id}/thermal` | 报警瞬间的热成像原始帧（统一帧，含 12 B 头） |
| DELETE | `/api/events/{id}` | 删除事件及其关联录像/快照 |

**设备指令（走 MQTT）**

| 方法 | 路径 | 说明 |
|---|---|---|
| POST | `/api/device/cmd` | `{"device":"3f2a1c","cmd":"ping"}` → 发布到 `<prefix>/<dev>/cmd` |
| POST | `/api/device/alarm` | 手动报警 `{"device":"aaa111","on":true,"seconds":10}` → ESP32 → STM32 蜂鸣器 |
| GET | `/api/device/status?device=aaa111` | 指定设备的 status / ack；不带参数时返回全局最近值 |
| GET | `/api/devices` | 多设备列表：camera / thermal / vision / mqtt 状态 |

**多设备实时层（第一阶段）**：ESP32 相机 WS 带 `device=<MAC 后 3 字节>`，
后端按设备创建独立的 `CameraService` / `ThermalService` / `VisionService`
（`models/DeviceRegistry`）。`/api/camera/*`、`/api/thermal/*`、`/api/vision/*`
支持 `?device=`；录像分段文件名/名称带 `<device>_` / `[device]` 前缀。
录像列表、事件、设置仍共享；设置下发目标是请求里的 `device`（值本身共享）。
不带 device 的旧固件归到 `default`。

**设备设置**

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/api/settings` | 体温阈值 / 亮度 / 主题 / 气体阈值 |
| PUT | `/api/settings` | 校验并保存；设备在线立即下发 `apply_settings`，离线则上线后补发 |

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
- 发布：`<prefix>/<dev>/cmd`（由 `/api/device/cmd`、`/api/device/alarm`、`/api/settings` 触发）；
- 设备上线（`status` 含 `"online":true`）时，自动补发一次 `{"cmd":"apply_settings",...}`，
  保证 ESP32/STM32 重启后能恢复体温阈值、亮度和主题；
- ESP32 把 STM32 的 ACK 转成 `<prefix>/<dev>/ack` JSON（`body_threshold` / `manual_alarm` /
  `set_time` / `set_brightness` / `set_theme` / `buzzer_test` / `query_settings`）。
- 实现：[`models/MqttSubscriber.{h,cc}`](models/MqttSubscriber.cc)（libmosquitto，后台线程 + 退避重连）；
- broker 部署与主题表见 [`doc/MQTT通道.md`](../doc/MQTT通道.md)、[`deploy/mqtt/`](deploy/mqtt)。

## 存储与留存

| 数据 | 位置 | 留存 |
|---|---|---|
| 任务 | SQLite `tasks` | 永久 |
| 录像元数据 | SQLite `recordings` | 随文件 |
| 普通录像分段 | `$O431_RECORDINGS_DIR/seg_<ms>.mp4` | **1 天**（`O431_VIDEO_RETENTION_HOURS`） |
| 报警录像分段 | 同上，`pinned=1`、`event_id=<id>` | **长期**（`O431_ALARM_RETENTION_DAYS=0`；可设配额） |
| 报警事件 / 快照 | SQLite `alarm_events` + `$O431_RECORDINGS_DIR/events/` | 随事件 |
| 热成像归档 | `$O431_DATA_DIR/thermal/YYYYMMDD-HH.bin` | **7 天** |
| 环境归档 | `$O431_DATA_DIR/env/YYYYMMDD-HH.bin` | **7 天** |
| 最新相机 / 热成像帧 | 内存 | 不保留 |
| MQTT 最近 status / ack | 内存 | 不保留 |

工作方式：

- **自动分段录像**：启动即开始（`O431_RECORD_AUTO=1`），每 `O431_RECORDING_SEGMENT_SEC`
  秒切一段；切段后由后台线程转 H.264 并写 SQLite，不阻塞 WS/MQTT 回调。
  相机断流时由独立轮转线程按时间切段，不会一直开着旧文件。
- **气体/手动报警事件**：F407 环境帧里的 `reserved[0]`（报警逻辑状态）优先，
  旧固件回退到 `buzzer` 位。第一次看到报警建事件（`warn`），连续响约 1.5 s
  升级为 `alarm`，停止 `O431_ALARM_POST_SEC` 秒后结束。事件开始时保存热成像帧和相机 JPEG。
- **跌倒事件**：`VisionService` 对检测结果做去抖——连续 2 帧 fall（约 0.4 s）确认，
  3 秒无 fall 结束；写入 `alarm_events`（`type=fall`、`level=alarm`），
  `note` 里保存检测框/置信度/帧数，并保存触发帧 JPEG + 热成像快照。
  事件时间同样参与录像 pin 和长期留存。
- **片段保护**：分段与 `[事件开始-pre, 事件结束+post]` 重叠时标为
  `kind=alarm`、`pinned=1`，普通留存清理不会删。保护粒度是**整个分段**，
  所以实际保留的前后时长会落在分段边界上。
- **清理**：启动时立即跑一轮，之后每 10 分钟一次；普通录像按时间删、遥测按
  文件 mtime 删、报警按天数/配额删。磁盘剩余低于 `O431_DISK_MIN_FREE_PCT`
  时，先删最旧普通录像，再删最旧报警事件。
- **遥测归档格式**（小端，每条 16 B 头 + 负载）：
  `u64 wallMs | u16 session | u32 tsMs | u16 len | payload`。
  热成像负载 1536 B、环境 12 B，按小时滚动，避免海量小文件。
  环境帧 `reserved[0]` 是 STM32 的报警逻辑状态（0 正常 / 1 预警 / 2 报警），
  静音时 `buzzer` 为 0 但该字段仍保留报警状态，报警事件不会漏记。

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
│   ├── StorageController.{h,cc}    # 存储状态 / 报警事件 REST
│   ├── SettingsController.{h,cc}   # 设置 / 手动报警
│   └── DeviceController.{h,cc}     # 设备指令 / MQTT 状态
├── models/
│   ├── CameraService.{h,cc}        # 帧缓冲、fps、自动分段录像 + 转码队列
│   ├── ThermalService.{h,cc}       # 热成像 / 环境解码、缓存、落盘/报警分发
│   ├── TelemetryStore.{h,cc}       # 热成像 / 环境按小时归档
│   ├── AlarmService.{h,cc}         # buzzer 位 -> 报警事件 + 快照 + 保护窗口
│   ├── RetentionService.{h,cc}     # 1 天 / 7 天 / 长期 + 磁盘兜底
│   ├── StorageConfig.h             # 留存策略环境变量
│   ├── SettingsRepository.{h,cc}   # 设置持久化 + apply_settings 组帧
│   ├── EventRepository.{h,cc}      # alarm_events 仓储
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

- `/api/recordings/stop` 的**最后一段**仍是同步转码（`posix_spawnp` + `waitpid`），
  会短暂阻塞该 HTTP 请求；中间分段在后台线程转码，不影响帧接收；
- 气体报警不重复做 ppm 换算；`warn/alarm` 优先用 STM32 上报的 `alarm_state`，
  旧固件才按连续响时长推断，**不区分预警和报警的具体浓度**；
- 跌倒事件按 2 帧确认、3 秒无 fall 结束；快速跌倒/短暂遮挡可能漏检，
  单帧误检也可能进入事件（只是会被去抖减少）；
- 报警保留粒度是**整个录像分段**（默认 10 分钟），不是精确裁剪到 pre/post 秒；
- 一个分段若同时覆盖气体与跌倒事件，`event_id` 只记录其中一个（保护逻辑仍会保留该段）；
- 磁盘兜底在空间不足时会删除最旧报警事件，即使 `O431_ALARM_RETENTION_DAYS=0`；
- WebSocket 广播没有背压控制，慢客户端靠 TCP 窗口自身限流；
- `test/` 目前只有脚手架，没有实际用例；
- 上传 token 是单一静态值（相机 / 遥测共用）。
