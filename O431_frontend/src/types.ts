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
