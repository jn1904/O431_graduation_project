# O431_frontend

Vue 3 + Vite + TypeScript 单页应用：**任务管理** 与 **摄像头监控**（实时预览 / 录制控制 / 录像回放）。

---

## 开发 / 构建

```bash
cd O431_frontend
npm install
npm run dev        # http://localhost:5173
```

| 脚本 | 作用 |
|---|---|
| `npm run dev` | 开发服务器（热更新） |
| `npm run build` | `type-check` + 生产构建（`dist/`） |
| `npm run preview` | 预览构建产物 |
| `npm run test:unit` | Vitest 单元测试 |
| `npm run lint` | oxlint + eslint |
| `npm run format` | Prettier |

## 后端代理

`vite.config.ts` 把 `/api` 反代到 `http://127.0.0.1:5555`，并开启 `ws: true`，
所以开发时不需要处理跨域，WebSocket（`/api/camera/live`、`/api/telemetry/live`）也会被正确转发。
`allowedHosts` 含 `.o431.dpdns.org`，经 Cloudflare Tunnel 访问时也能用。

## 视图与组件

| 文件 | 职责 |
|---|---|
| `src/App.vue` | 布局 + 顶部「任务管理 / 摄像头」切换（tab，无路由） |
| `src/components/CameraPage.vue` | 摄像头页：状态、录制开始/停止、录像列表与回放 |
| `src/components/MjpegPlayer.vue` | 订阅 `/api/camera/live`，把二进制 JPEG 帧渲染到 canvas |
| `src/components/TaskForm.vue` / `TaskItem.vue` | 任务增删改 |
| `src/api.ts` | REST 封装（任务、相机、录像） |
| `src/types.ts` | `Task` / `Recording` 等类型定义 |

> `src/components/` 里的 `HelloWorld.vue`、`TheWelcome.vue`、`WelcomeItem.vue`
> 是 Vite 模板残留，当前页面没有引用，可以删。

## 状态

- ✅ 任务管理、相机实时预览、录制开始/停止、录像列表与回放
- 🚧 **热成像视图未实现**：后端已提供 `/api/thermal/latest`（统一帧二进制）与
  `/api/telemetry/live`（WebSocket 推送，MQTT 收到的帧也会转发到这里）。
  建议实现方式：解析 12 字节头 + 768 个 int16（大端，0.01 °C，无效值 `0xCAA6`），
  Canvas `putImageData` 32×24 → 放大到显示区域，配伪彩色查找表（可复用
  `doc/tools/overlay_thermal.py` 的配色思路）。格式见
  [`doc/MLX90642帧格式.md`](../doc/MLX90642帧格式.md)。
- 前端目前只有「任务」/「相机」两个 tab，没有路由（`App.vue` 里用 `v-if` 切换）。

## 目录

```
O431_frontend/
├── src/
│   ├── main.ts                 # 入口
│   ├── App.vue                 # 布局 + tab 切换 + 任务列表
│   ├── api.ts                  # REST 封装
│   ├── types.ts                # 类型
│   ├── components/             # CameraPage / MjpegPlayer / TaskForm / TaskItem
│   └── assets/                 # base.css / main.css
├── vite.config.ts              # /api 代理（含 WebSocket）
├── package.json                # engines: node ^22.18 || >=24.12
└── README.md
```
