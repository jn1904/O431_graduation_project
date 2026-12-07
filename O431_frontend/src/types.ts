export interface Recording {
  id: number
  name: string
  file: string
  frameCount: number
  fps: number
  sizeBytes: number
  durationMs: number
  createdAt: string
  url: string
  format: 'mp4' | 'mjpeg'
}

export interface CameraStatus {
  online?: boolean
  fps?: number
  frameSize?: number
  recording?: boolean
  recordedFrames?: number
  recordedMs?: number
  recordingName?: string
  lastFrameAt?: number
  lastFrameAgoMs?: number
}

export interface DeviceStatus {
  connected: boolean
  enabled: boolean
  host: string
  port: number
  prefix: string
  lastStatus: string
  lastAck: string
  video?: boolean
  lastDevice?: string
  lastSeenAt?: number
  lastSeenAgoMs?: number
}

/** /api/devices 返回的一台设备 */
export interface DeviceInfo {
  id: string
  online: boolean
  camera?: CameraStatus
  thermal?: Record<string, unknown>
  vision?: VisionStatus
  mqtt?: {
    lastStatus?: string
    lastAck?: string
    lastSeenAt?: number
    lastSeenAgoMs?: number
  }
}

/** 统一帧 0x02：32x24 热像素（单位 0.01°C） */
export interface ThermalReading {
  kind: 'thermal'
  session: number
  timestampMs: number
  values: Int16Array
  minC: number
  maxC: number
  validPixels: number
}

/** 统一帧 0x03：环境数据 */
export interface EnvReading {
  kind: 'env'
  session: number
  timestampMs: number
  temperatureC: number
  humidityRh: number
  gasRaw: number
  buzzer: boolean
  /** 报警逻辑状态：0 正常 / 1 预警 / 2 报警（不受设备静音影响） */
  alarmState: number
  /** 气体数据无效（DO 悬空/中间电平）；旧固件恒为 false */
  gasInvalid: boolean
  /** 气体输入为 DO 数字模式 */
  gasDigital: boolean
}

/** 后端 alarm_events 表里的一条事件（气体 / 手动 / 跌倒） */
export interface AlarmEvent {
  id: number
  type: string
  level: string
  startedAtMs: number
  endedAtMs: number
  ongoing: boolean
  temp: number
  humidity: number
  gasRaw: number
  buzzer: number
  thermalFile: string
  snapshotFile: string
  note: string
  snapshotUrl?: string
  thermalUrl?: string
  detail?: {
    kind?: string
    frames?: number
    maxConf?: number
    detections?: VisionBox[]
  }
}

/** 后端持久化的设备设置 */
export interface Settings {
  bodyTempLowC: number
  bodyTempHighC: number
  brightness: number
  theme: 'light' | 'dark'
  gasWarnPpm: number
  gasAlarmPpm: number
  /** 调试：MQ-5 走 AO 模拟量还是 DO 数字量 */
  gasInputMode: 'ao' | 'do'
  /** DO 模式下低电平是否代表报警（LM393 模块通常为 true） */
  gasDoActiveLow: boolean
  published?: boolean
  device?: string
}

export type TelemetryFrame = ThermalReading | EnvReading

export type LogLevel = 'info' | 'warn' | 'alarm'

export interface LogEvent {
  id: number
  at: number
  level: LogLevel
  text: string
}

/** YOLO 检测框（坐标归一化 0~1） */
export interface VisionBox {
  model: 'fall' | 'pose'
  cls: number
  label: string
  conf: number
  box: [number, number, number, number]
}

export interface VisionStatus {
  enabled: boolean
  url: string
  requests: number
  errors: number
  lastMs: number
  alarm: boolean
  detections: VisionBox[]
  lastError?: string
  lastResultAgeMs: number
  inFlight?: boolean
}

export type ThemeMode = 'light' | 'dark'
