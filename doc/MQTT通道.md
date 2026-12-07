# MQTT 通道（遥测 + 指令）

> 2026-10-25 定稿：**相机 JPEG 走 WebSocket，其余数据与指令走 MQTT。**
> 相机那条链路（JPG 帧、自适应码率、断线重连）保持原样，本文只描述 MQTT 这一路。

---

## 1. 为什么这么分

| 数据 | 通道 | 原因 |
|---|---|---|
| 相机 JPEG（~20 KB/帧、~10-30 fps） | **WebSocket** | 单帧大、频率高，长连接直发最省；broker 中转只会多一跳 |
| 热成像（1549 B、~2.5 Hz） | **MQTT** | 有成熟的重连/QoS/LWT，断线、离线、掉线检测都不用自己写 |
| 环境数据（25 B、2 Hz） | **MQTT** QoS1 | 低频但要可靠，丢一帧就是一个数据空洞 |
| 指令下行 / 回执 | **MQTT** | 与遥测同一条链路，设备只需一个客户端 |

设备侧两条链路**互相独立**：MQTT 掉线不影响相机推流，反之亦然。

---

## 2. Broker 部署

### 2.1 本机现状

- 系统装的是 **mosquitto 2.0.22**，发行版默认实例监听 `127.0.0.1:1883`（配置在
  `/etc/mosquitto/`，归 root 管），ESP32 连不上；
- 仓库内另带一份**开发用配置**，监听 `0.0.0.0:1884`，普通用户即可启动：

```bash
O431_backend/deploy/mqtt/start-dev-broker.sh     # 前台运行，Ctrl-C 退出
# 或交给 systemd / supervisor 托管
```

| 文件 | 说明 |
|---|---|
| [`O431_backend/deploy/mqtt/mosquitto.conf`](../O431_backend/deploy/mqtt/mosquitto.conf) | 端口 1884、开发期匿名、报文上限 256 KB、持久化到 `.cache/mosquitto/` |
| [`O431_backend/deploy/mqtt/start-dev-broker.sh`](../O431_backend/deploy/mqtt/start-dev-broker.sh) | 启动脚本（建数据目录后 `exec mosquitto -c`） |

### 2.2 生产部署要点

```conf
listener 1883 0.0.0.0
allow_anonymous false
password_file /etc/mosquitto/o431.passwd
acl_file      /etc/mosquitto/o431.acl

max_packet_size 65536
max_queued_messages 1000
persistence true
```

```bash
mosquitto_passwd -c /etc/mosquitto/o431.passwd o431-cam     # 设备账号
mosquitto_passwd    /etc/mosquitto/o431.passwd o431-viewer  # 后端账号
```

```conf
# /etc/mosquitto/o431.acl —— 设备只能发自己的主题、收自己的指令
user o431-cam
topic write o431/+/thermal
topic write o431/+/env
topic write o431/+/status
topic write o431/+/ack
topic read  o431/+/cmd

user o431-viewer
topic read o431/#
```

- 公网不要直接开 1883；走隧道（Cloudflare Tunnel 有 TCP 模式）或 8883 + TLS 双向证书；
- 后端账号只需要读 `o431/#`、写 `o431/+/cmd`。

---

## 3. 主题与负载

设备 ID = **WiFi STA MAC 后 3 字节**（6 位小写 hex，如 `3f2a1c`），
主题前缀默认 `o431`，两者都来自配网页面（见 §5）。

| 主题 | 方向 | 负载 | QoS | retain | 说明 |
|---|---|---|---|---|---|
| `<prefix>/<dev>/thermal` | 设备 → 后端 | 统一帧 `0x02`（1549 B） | 0 | 0 | 热成像走 QoS0：可丢，降延迟 |
| `<prefix>/<dev>/env` | 设备 → 后端 | 统一帧 `0x03`（25 B） | 1 | 0 | 环境数据要可靠 |
| `<prefix>/<dev>/status` | 设备 → 后端 | `{"online":true}` | 1 | **1** | 上线发 true；掉线靠 LWT 发 false |
| `<prefix>/<dev>/ack` | 设备 → 后端 | `{"ack":"ping","ok":true,...}`；STM32 ACK 为 `{"ack":"manual_alarm","ok":true,"seq":..,"value0":..}` | 1 | 0 | 指令执行回执 |
| `<prefix>/<dev>/cmd` | 后端 → 设备 | `reboot` / `ping` / `manual_alarm` / `body_threshold` / `set_brightness` / `set_theme` / `buzzer_test` / `apply_settings` | 1 | 0 | 下发给设备的指令 |

统一帧定义见 [`MLX90642帧格式.md`](./MLX90642帧格式.md)，三端共用
[`shared/telemetry/telemetry_frame.h`](../shared/telemetry/telemetry_frame.h)：

```
0x4F | ver 0x01 | type | flags | session(u16 LE) | tsMs(u32 LE) | len(u16 LE) | payload | XOR
```

- `thermal` 主题的负载 = **完整统一帧**（含 12 字节头 + 1536 B 负载 + 校验和）；
- `env` 主题同理（12 + 12 + 1 = 25 B）；
- `status` / `ack` / `cmd` 是**纯 JSON 文本**，不套统一帧（后端解析时按主题名区分）。

---

## 4. 设备侧实现（ESP32-CAM）

代码：[`ESP32/main/mqtt_uplink.c`](../ESP32/main/mqtt_uplink.c)

| 项 | 值 |
|---|---|
| 客户端 | esp-mqtt（IDF v6.1 里是组件管理器依赖 `espressif/mqtt`，见 `main/idf_component.yml`） |
| client id | `o431-cam-<mac 后 6 位>` |
| keepalive | 30 s，自动重连 3 s |
| 发送缓冲 | `buffer.out_size = 4096`（够 1549 B 帧 + 头部） |
| LWT | `status` = `{"online":false}`，QoS1，retain |
| 上线 | 订阅 `<prefix>/<dev>/cmd`，发布 `{"online":true}` retaine |
| 指令 | `reboot` / `ping` 本地处理；体温阈值、手动报警、亮度、主题、蜂鸣器自检转发给 STM32（UART 统一帧 `0x04`），STM32 回 `0x05` 后转 MQTT `ack`；`apply_settings` 由后端保存设置/上线补发时使用 |
| 校时 | NTP 同步后经 UART2 发 `SET_TIME`（UTC + 时区分钟），每 10 分钟和 F407 重启时补发 |

数据来源：[`uart_bridge.c`](../ESP32/main/uart_bridge.c) 从 UART2 收 F407 的字节流，
用 `o431_frame_scan()` 切帧 → 补会话号（F407 时间戳回跳就自增）→ 差分更新校验和
→ 按帧类型调用 `o431_mqtt_publish_frame()`。

UART2 引脚：**ESP32 GPIO13(RX) ← F407 PD5(TX)，GPIO14(TX) → F407 PD6(RX)**，
460800 8N1，必须共地。UART0（GPIO1/3）留给烧录与串口日志，不要接 F407。

---

## 5. 配置入口（配网页面）

配网页面（`http://192.168.4.1`）新增「MQTT（遥测 / 指令）」区域，字段存 NVS：

| 字段 | 默认值 | 说明 |
|---|---|---|
| MQTT 服务器 | `192.168.74.201` | broker 主机名 / IP，**不要**带 `mqtt://` |
| MQTT 端口 | `1884` | 1~65535 |
| MQTT 用户名 | 空 | 空 = 匿名 |
| MQTT 密码 | 空 | 留空 = 不修改（与 WiFi 密码一致） |
| 主题前缀 | `o431` | 与后端 `O431_MQTT_PREFIX` 一致 |

相机 WebSocket 地址仍是原来的字段，两套配置互不影响。
配置默认值定义在 [`ESP32/main/config_store.h`](../ESP32/main/config_store.h)
（`O431_DEFAULT_MQTT_HOST/PORT/PREFIX`）。

---

## 6. 后端实现

| 组件 | 作用 |
|---|---|
| [`models/MqttSubscriber.{h,cc}`](../O431_backend/models/MqttSubscriber.cc) | libmosquitto 后台线程：订阅 `thermal/env/status/ack`（可选 `video`），解析统一帧 → 喂服务 → 广播；断线 1→15 s 退避；提供 `publishCommand()` |
| [`models/LiveHub.{h,cc}`](../O431_backend/models/LiveHub.h) | 进程内观众登记表（camera / telemetry 各一份），WS 与 MQTT 共用，MQTT 收到的帧可以推给浏览器 WS 订阅者 |
| [`controllers/DeviceController.{h,cc}`](../O431_backend/controllers/DeviceController.cc) | `POST /api/device/cmd` 下发指令、`GET /api/device/status` 查看 MQTT 状态与最近 status/ack |
| [`controllers/SettingsController.{h,cc}`](../O431_backend/controllers/SettingsController.cc) | `GET/PUT /api/settings`、`POST /api/device/alarm`；设备上线时由 MqttSubscriber 补发 `apply_settings` |

**环境变量**（都有默认值）：

| 变量 | 默认 | 说明 |
|---|---|---|
| `O431_MQTT_HOST` | `127.0.0.1` | broker 地址 |
| `O431_MQTT_PORT` | `1884` | broker 端口 |
| `O431_MQTT_USER` / `O431_MQTT_PASS` | 空 | 认证（空 = 匿名） |
| `O431_MQTT_PREFIX` | `o431` | 主题前缀 |
| `O431_MQTT_VIDEO` | `0` | 置 1 时同时订阅 `video` 主题（JPEG 走 MQTT） |
| `O431_MQTT_CLIENT_ID` | `o431-backend` | client id |

编译时找不到 libmosquitto 也能编过：CMake 会告警并定义 `O431_HAVE_MQTT=0`，
MQTT 相关接口退化为失败（HTTP/WS 功能不受影响）。

---

## 7. 联调步骤

```bash
# 1) broker
O431_backend/deploy/mqtt/start-dev-broker.sh &

# 2) 后端（订阅遥测、提供指令接口）
cd O431_backend && ./build/O431_backend &

# 3) 用命令行验证收发（装 mosquitto-clients 后）
mosquitto_pub -h 127.0.0.1 -p 1884 -t o431/3f2a1c/env -m '{"probe":1}'
mosquitto_sub -h 127.0.0.1 -p 1884 -t 'o431/+/cmd' -v

# 4) 下发指令
curl -X POST localhost:5555/api/device/cmd \
     -H 'Content-Type: application/json' \
     -d '{"device":"3f2a1c","cmd":"ping"}'

# 5) 看后端 MQTT 状态
curl localhost:5555/api/device/status
```

没装 `mosquitto-clients` 时，可用仓库外的任意 MQTT 客户端；开发机上也验证过
用 `libmosquitto` 写 10 行测试程序完成收发。

---

## 8. 已验证（2026-10-25）

| 场景 | 结果 |
|---|---|
| broker 监听 `0.0.0.0:1884` | `127.0.0.1` 与局域网 `192.168.74.201` 均可连 |
| 发一帧热成像 + 一帧环境 → 后端 | `/api/thermal/status`：hasFrame=true、session=4660、ts=123456、frameSize=1536、env 温度 26.4 °C / 湿度 58% |
| `/api/thermal/latest` | 1549 B，magic/type/session/ts/len/checksum 全部正确 |
| 浏览器 WS `/api/telemetry/live` | 收到同一帧，像素 22.00 / 36.00 / 22.62 °C（MQTT → LiveHub → WS 通了） |
| `POST /api/device/cmd` | 订阅端收到 `o431/3f2a1c/cmd {"cmd":"reboot"}`；设备 ID 非 hex → 400 |
| 设备回执 → `/api/device/status` | lastStatus / lastAck 正确记录 |

---

## 9. 排错

| 现象 | 排查 |
|---|---|
| 后端日志 `MQTT: 连接失败` | broker 没起 / 端口不对 / 被防火墙挡（`ss -ltn | grep 1884`） |
| 设备日志 `broker 断开，自动重连中` | 配网页 MQTT 地址写错，或 ESP32 与 broker 不同网段 |
| `/api/thermal/status` 一直 `hasFrame:false` | 看 ESP32 日志 `遥测: 收 N 帧 / MQTT 发 M`，若"收 0"则是 UART 接线/波特率；若"收 N 发 0"则是 broker 未连 |
| 浏览器收不到热成像 | 前端还在走老 WS 上传路径？检查 ESP32 是否已切 MQTT；后端日志应有 `MQTT thermal` |
| `POST /api/device/cmd` 返回 503 | 后端 MQTT 未连接（`/api/device/status` 的 `connected` 为 false） |
| ack 收不到 | 设备没订阅 `cmd`（检查前缀/MAC 是否和后端 `device` 参数一致） |
