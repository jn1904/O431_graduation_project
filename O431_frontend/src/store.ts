import { reactive } from 'vue'

import { cameraApi, deviceApi, devicesApi, settingsApi, visionApi } from './api'
import { gasFromEnv, gasLevel } from './lib/gas'
import { decodeFrame } from './lib/telemetry'
import type {
  CameraStatus,
  DeviceInfo,
  DeviceStatus,
  EnvReading,
  LogEvent,
  LogLevel,
  Settings,
  ThemeMode,
  ThermalReading,
  VisionBox,
  VisionStatus,
} from './types'

const THEME_KEY = 'o431.theme'
const OVERLAY_KEY = 'o431.overlay'
const DEVICE_KEY = 'o431.device'
const MAX_EVENTS = 60

const DEFAULT_SETTINGS: Settings = {
  bodyTempLowC: 36.0,
  bodyTempHighC: 37.2,
  brightness: 95,
  theme: 'light',
  gasWarnPpm: 50,
  gasAlarmPpm: 200,
  gasInputMode: 'do',
  gasDoActiveLow: true,
}

// 读取主题：本地存储优先，否则跟随系统
function readTheme(): ThemeMode {
  const saved = localStorage.getItem(THEME_KEY)
  if (saved === 'light' || saved === 'dark') return saved
  return window.matchMedia('(prefers-color-scheme: dark)').matches ? 'dark' : 'light'
}

function applyTheme(mode: ThemeMode) {
  document.documentElement.dataset.theme = mode
}

export const store = reactive({
  cameraStatus: {} as CameraStatus,
  videoWsState: 'idle' as 'idle' | 'open' | 'closed',
  telemetryConnected: false,
  env: null as EnvReading | null,
  thermal: null as ThermalReading | null,
  /* 到达本机的时间（墙钟）。设备帧里的时间戳是开机计时，不能直接和 Date.now() 比 */
  envAt: null as number | null,
  thermalAt: null as number | null,
  device: null as DeviceStatus | null,
  devices: [] as DeviceInfo[],
  selectedDevice: localStorage.getItem(DEVICE_KEY) ?? '',
  overlay: localStorage.getItem(OVERLAY_KEY) === '1',
  theme: readTheme(),
  settings: { ...DEFAULT_SETTINGS } as Settings,
  events: [] as LogEvent[],

  /* YOLO 检测 */
  visionEnabled: false,
  visionDetections: [] as VisionBox[],
  visionAlarm: false,
  visionMs: 0,
  visionConnected: false,
  visionError: '',
})

applyTheme(store.theme)

let eventId = 0
let lastGasLevel = 'no-data'
let lastBuzzer = false
let lastBodyEventAt = 0
let started = false
let telemetryWs: WebSocket | null = null
let telemetryRetry: number | undefined
let statusTimer: number | undefined
let deviceTimer: number | undefined
let devicesTimer: number | undefined
let visionWs: WebSocket | null = null
let visionRetry: number | undefined
let visionTimer: number | undefined
let previousVisionAlarm = false
/* 首次加载设备列表时自动纠正 localStorage 里的旧设备，只做一次 */
let deviceAutoPicked = false

// 追加事件并限制条数
export function addEvent(level: LogLevel, text: string) {
  store.events.unshift({ id: ++eventId, at: Date.now(), level, text })
  if (store.events.length > MAX_EVENTS) store.events.pop()
}

export function setTheme(mode: ThemeMode) {
  store.theme = mode
  localStorage.setItem(THEME_KEY, mode)
  applyTheme(mode)
}

export function toggleTheme() {
  setTheme(store.theme === 'dark' ? 'light' : 'dark')
}

export function setOverlay(on: boolean) {
  store.overlay = on
  localStorage.setItem(OVERLAY_KEY, on ? '1' : '0')
}

export function applySettings(settings: Settings) {
  store.settings = { ...settings }
}

// 拉取后端设置，失败沿用默认值
async function loadSettings() {
  try {
    applySettings(await settingsApi.get())
  } catch {
    /* 后端未就绪时沿用默认值 */
  }
}

/** 保存设置：后端持久化并通过 MQTT 下发到 ESP32/STM32 */
export async function saveSettings(patch: Partial<Settings>): Promise<Settings> {
  const res = await settingsApi.update({ ...patch, device: store.selectedDevice })
  applySettings(res)
  addEvent(
    'info',
    res.published ? '设置已下发到设备' : '设置已保存（设备离线，上线后自动下发）',
  )
  return res
}

/** 手动报警（STM32 蜂鸣器），发往当前选中的设备 */
export async function triggerManualAlarm(on: boolean, seconds: number) {
  await deviceApi.alarm(store.selectedDevice, on, seconds)
  addEvent(on ? 'alarm' : 'info', on ? `手动报警已触发（${seconds} 秒）` : '手动报警已停止')
}

function deviceQuery(device: string) {
  return device ? `?device=${encodeURIComponent(device)}` : ''
}

// 建立遥测 WebSocket 并处理帧
function connectTelemetry(device: string) {
  const proto = window.location.protocol === 'https:' ? 'wss' : 'ws'
  const socket = new WebSocket(
    `${proto}://${window.location.host}/api/telemetry/live${deviceQuery(device)}`,
  )
  socket.binaryType = 'arraybuffer'
  telemetryWs = socket

  socket.onopen = () => {
    store.telemetryConnected = true
    addEvent('info', '遥测通道已连接')
  }

  socket.onmessage = (event) => {
    if (!(event.data instanceof ArrayBuffer)) return
    const frame = decodeFrame(event.data)
    if (!frame) return

    if (frame.kind === 'thermal') {
      store.thermal = frame
      store.thermalAt = Date.now()
      const now = Date.now()
      const high = store.settings.bodyTempHighC
      const low = store.settings.bodyTempLowC
      if (frame.validPixels > 0 && frame.maxC > high && now - lastBodyEventAt > 60000) {
        lastBodyEventAt = now
        addEvent(
          'warn',
          `热成像最高温 ${frame.maxC.toFixed(1)} °C（阈值 ${low.toFixed(1)}–${high.toFixed(1)} °C）`,
        )
      }
      return
    }

    store.env = frame
    store.envAt = Date.now()
    const level = gasLevel(gasFromEnv(frame, store.settings.gasInputMode))
    if (level !== lastGasLevel) {
      if (level === 'alarm') addEvent('alarm', '可燃气体浓度达到报警阈值')
      else if (level === 'warn') addEvent('warn', '可燃气体浓度偏高（预警）')
      else if (level === 'safe' && lastGasLevel !== 'no-data') addEvent('info', '气体浓度恢复正常')
      lastGasLevel = level
    }
    if (frame.buzzer !== lastBuzzer) {
      addEvent(frame.buzzer ? 'alarm' : 'info', frame.buzzer ? '蜂鸣器开始鸣响' : '蜂鸣器停止鸣响')
      lastBuzzer = frame.buzzer
    }
  }

  socket.onclose = () => {
    store.telemetryConnected = false
    if (telemetryWs === socket) {
      telemetryWs = null
      telemetryRetry = window.setTimeout(
        () => connectTelemetry(store.selectedDevice),
        2000,
      )
    }
  }

  socket.onerror = () => socket.close()
}

let previousOnline: boolean | undefined
let previousDevice: boolean | undefined

// 拉取摄像头状态并播报上下线
async function fetchStatus() {
  try {
    store.cameraStatus = await cameraApi.status(store.selectedDevice)
    const online = store.cameraStatus.online === true
    const prev = previousOnline
    if (prev !== undefined && online !== prev) {
      addEvent(online ? 'info' : 'warn', online ? '摄像头已上线' : '摄像头离线')
    }
    previousOnline = online
  } catch {
    /* 后端未就绪时保持上一状态 */
  }
}

// 每秒轮询摄像头状态
async function pollStatus() {
  await fetchStatus()
  statusTimer = window.setTimeout(pollStatus, 1000)
}

// 拉取 MQTT 设备状态并播报通道变化
async function fetchDevice() {
  try {
    store.device = await deviceApi.status(store.selectedDevice)
    const connected = store.device.connected
    if (previousDevice !== undefined && connected !== previousDevice) {
      addEvent(connected ? 'info' : 'warn', connected ? 'MQTT 设备通道已连接' : 'MQTT 设备通道断开')
    }
    previousDevice = connected
  } catch {
    /* ignore */
  }
}

// 每 2 秒轮询设备状态
async function pollDevice() {
  await fetchDevice()
  deviceTimer = window.setTimeout(pollDevice, 2000)
}

// 拉取设备列表
async function fetchDevices() {
  try {
    store.devices = await devicesApi.list()
  } catch {
    /* 后端未就绪 */
  }
}

/** 首次拿到设备列表后自动切到在线设备（仅一次，之后用户手动选择不再干预） */
function autoPickDeviceOnce() {
  if (deviceAutoPicked || store.devices.length === 0) return

  const current = store.devices.find((d) => d.id === store.selectedDevice)
  if (!current || !current.online) {
    const pick = store.devices.find((d) => d.online) ?? store.devices[0]
    if (pick && pick.id !== store.selectedDevice) {
      selectDevice(pick.id)
    }
  }
  deviceAutoPicked = true
}

// 每 2 秒轮询设备列表
async function pollDevices() {
  await fetchDevices()
  autoPickDeviceOnce()

  devicesTimer = window.setTimeout(pollDevices, 2000)
}

// 关闭遥测连接并清理重试
function closeTelemetry() {
  if (telemetryRetry) {
    window.clearTimeout(telemetryRetry)
    telemetryRetry = undefined
  }
  if (telemetryWs) {
    telemetryWs.onclose = null
    telemetryWs.close()
    telemetryWs = null
  }
  store.telemetryConnected = false
}

// 关闭视觉连接并清理重试
function closeVision() {
  if (visionRetry) {
    window.clearTimeout(visionRetry)
    visionRetry = undefined
  }
  if (visionWs) {
    visionWs.onclose = null
    visionWs.close()
    visionWs = null
  }
  store.visionConnected = false
}

/** 切换当前查看的设备：重连该设备的实时流并立即刷新状态 */
export function selectDevice(device: string) {
  if (device === store.selectedDevice) return;

  store.selectedDevice = device
  localStorage.setItem(DEVICE_KEY, device)
  store.env = null
  store.thermal = null
  store.envAt = null
  store.thermalAt = null
  store.cameraStatus = {}
  store.device = null
  store.visionEnabled = false
  store.visionDetections = []
  store.visionAlarm = false
  store.visionMs = 0
  store.visionError = ''

  lastGasLevel = 'no-data'
  lastBuzzer = false
  lastBodyEventAt = 0
  previousVisionAlarm = false
  previousOnline = undefined
  previousDevice = undefined

  closeTelemetry()
  closeVision()

  connectTelemetry(device)
  connectVision(device)

  void fetchStatus()
  void fetchDevice()
  void fetchVision()

  addEvent('info', device ? `切换到设备 ${device}` : '切换到默认设备')
}

/* ---------------- YOLO 检测 ---------------- */

// 建立 YOLO 检测 WebSocket
function connectVision(device: string) {
  const proto = window.location.protocol === 'https:' ? 'wss' : 'ws'
  const socket = new WebSocket(
    `${proto}://${window.location.host}/api/vision/live${deviceQuery(device)}`,
  )
  visionWs = socket

  socket.onopen = () => {
    store.visionConnected = true
  }

  socket.onmessage = (event) => {
    if (typeof event.data !== 'string') return

    try {
      const msg = JSON.parse(event.data) as {
        type?: string
        detections?: VisionBox[]
        alarm?: boolean
        ms?: number
      }
      if (msg.type !== 'detections' || !Array.isArray(msg.detections)) return

      store.visionDetections = msg.detections
      store.visionAlarm = msg.alarm === true
      store.visionMs = typeof msg.ms === 'number' ? msg.ms : 0

      if (store.visionAlarm !== previousVisionAlarm) {
        addEvent(
          store.visionAlarm ? 'alarm' : 'info',
          store.visionAlarm ? 'YOLO：检测到跌倒' : 'YOLO：跌倒告警解除',
        )
        previousVisionAlarm = store.visionAlarm
      }
    } catch {
      /* 非 JSON，忽略 */
    }
  }

  socket.onclose = () => {
    store.visionConnected = false
    if (visionWs === socket) {
      visionWs = null
      visionRetry = window.setTimeout(
        () => connectVision(store.selectedDevice),
        3000,
      )
    }
  }

  socket.onerror = () => socket.close()
}

// 拉取视觉检测状态
async function fetchVision() {
  try {
    const st = await visionApi.status(store.selectedDevice)
    store.visionEnabled = st.enabled
    store.visionError = st.lastError ?? ''
    if (!st.enabled) {
      store.visionDetections = []
      store.visionAlarm = false
      previousVisionAlarm = false
    }
  } catch {
    /* 后端未就绪 */
  }
}

// 每 3 秒轮询视觉状态
async function pollVision() {
  await fetchVision()
  visionTimer = window.setTimeout(pollVision, 3000)
}

// 开启/关闭 YOLO 检测
export async function setVisionEnabled(on: boolean) {
  try {
    const st = await visionApi.setEnabled(on, store.selectedDevice)
    store.visionEnabled = st.enabled
    store.visionError = st.lastError ?? ''
    if (!st.enabled) {
      store.visionDetections = []
      store.visionAlarm = false
      previousVisionAlarm = false
    }
    addEvent('info', on ? 'YOLO 检测已开启' : 'YOLO 检测已关闭')
  } catch (e) {
    addEvent('warn', `YOLO 开关失败：${e instanceof Error ? e.message : String(e)}`)
  }
}

// 启动所有轮询与连接
export function startMonitor() {
  if (started) return
  started = true
  deviceAutoPicked = false
  connectTelemetry(store.selectedDevice)
  connectVision(store.selectedDevice)
  void loadSettings()
  void pollStatus()
  void pollDevice()
  void pollVision()
  void pollDevices()
}

// 停止所有轮询与连接
export function stopMonitor() {
  started = false
  closeTelemetry()
  closeVision()
  if (statusTimer) window.clearTimeout(statusTimer)
  if (deviceTimer) window.clearTimeout(deviceTimer)
  if (devicesTimer) window.clearTimeout(devicesTimer)
  if (visionTimer) window.clearTimeout(visionTimer)
}

/** 设置页「刷新」：立即重取设备列表、摄像头与设备状态 */
export async function refreshNow() {
  await fetchDevices()

  deviceAutoPicked = false
  autoPickDeviceOnce()

  if (store.selectedDevice) {
    await fetchStatus()
    await fetchDevice()
  }

  await loadSettings()
}
