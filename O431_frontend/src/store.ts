import { reactive } from 'vue'

import { cameraApi, deviceApi, visionApi } from './api'
import { gasFromEnv, gasLevel } from './lib/gas'
import { decodeFrame } from './lib/telemetry'
import type {
  CameraStatus,
  DeviceStatus,
  EnvReading,
  LogEvent,
  LogLevel,
  ThemeMode,
  ThermalReading,
  VisionBox,
  VisionStatus,
} from './types'

const THEME_KEY = 'o431.theme'
const OVERLAY_KEY = 'o431.overlay'
const MAX_EVENTS = 60
const BODY_WARN_C = 37.3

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
  overlay: localStorage.getItem(OVERLAY_KEY) === '1',
  theme: readTheme(),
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
let visionWs: WebSocket | null = null
let visionRetry: number | undefined
let visionTimer: number | undefined
let previousVisionAlarm = false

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

function connectTelemetry() {
  const proto = window.location.protocol === 'https:' ? 'wss' : 'ws'
  const socket = new WebSocket(`${proto}://${window.location.host}/api/telemetry/live`)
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
      if (frame.validPixels > 0 && frame.maxC > BODY_WARN_C && now - lastBodyEventAt > 60000) {
        lastBodyEventAt = now
        addEvent('warn', `热成像最高温 ${frame.maxC.toFixed(1)} °C（参考 36.0–37.2 °C）`)
      }
      return
    }

    store.env = frame
    store.envAt = Date.now()
    const level = gasLevel(gasFromEnv(frame))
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
      telemetryRetry = window.setTimeout(connectTelemetry, 2000)
    }
  }

  socket.onerror = () => socket.close()
}

let previousOnline: boolean | undefined
let previousDevice: boolean | undefined

async function pollStatus() {
  try {
    store.cameraStatus = await cameraApi.status()
    const online = store.cameraStatus.online === true
    const prev = previousOnline
    if (prev !== undefined && online !== prev) {
      addEvent(online ? 'info' : 'warn', online ? '摄像头已上线' : '摄像头离线')
    }
    previousOnline = online
  } catch {
    /* 后端未就绪时保持上一状态 */
  }
  statusTimer = window.setTimeout(pollStatus, 1000)
}

async function pollDevice() {
  try {
    store.device = await deviceApi.status()
    const connected = store.device.connected
    if (previousDevice !== undefined && connected !== previousDevice) {
      addEvent(connected ? 'info' : 'warn', connected ? 'MQTT 设备通道已连接' : 'MQTT 设备通道断开')
    }
    previousDevice = connected
  } catch {
    /* ignore */
  }
  deviceTimer = window.setTimeout(pollDevice, 2000)
}

/* ---------------- YOLO 检测 ---------------- */

function connectVision() {
  const proto = window.location.protocol === 'https:' ? 'wss' : 'ws'
  const socket = new WebSocket(`${proto}://${window.location.host}/api/vision/live`)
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
      visionRetry = window.setTimeout(connectVision, 3000)
    }
  }

  socket.onerror = () => socket.close()
}

async function pollVision() {
  try {
    const st = await visionApi.status()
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
  visionTimer = window.setTimeout(pollVision, 3000)
}

export async function setVisionEnabled(on: boolean) {
  try {
    const st = await visionApi.setEnabled(on)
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

export function startMonitor() {
  if (started) return
  started = true
  connectTelemetry()
  connectVision()
  void pollStatus()
  void pollDevice()
  void pollVision()
}

export function stopMonitor() {
  started = false
  if (telemetryRetry) window.clearTimeout(telemetryRetry)
  if (telemetryWs) telemetryWs.close()
  telemetryWs = null
  if (statusTimer) window.clearTimeout(statusTimer)
  if (deviceTimer) window.clearTimeout(deviceTimer)
  if (visionRetry) window.clearTimeout(visionRetry)
  if (visionWs) visionWs.close()
  visionWs = null
  if (visionTimer) window.clearTimeout(visionTimer)
}

/** 设置页「刷新」：立即重取摄像头与设备状态 */
export async function refreshNow() {
  try {
    store.cameraStatus = await cameraApi.status()
  } catch {
    /* ignore */
  }
  try {
    store.device = await deviceApi.status()
  } catch {
    /* ignore */
  }
}
