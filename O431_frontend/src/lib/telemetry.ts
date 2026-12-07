import type { EnvReading, ThermalReading, TelemetryFrame } from '../types'

// 统一遥测帧：魔数0x4F+版本+类型(0x01视频/0x02热成像/0x03环境)+标志+会话ID+时间戳ms+负载长度+负载+XOR校验和
const MAGIC = 0x4f
const HEADER_LEN = 12
const TYPE_THERMAL = 0x02
const TYPE_ENV = 0x03
const THERMAL_COLS = 32
const THERMAL_ROWS = 24
const THERMAL_PIXELS = THERMAL_COLS * THERMAL_ROWS
const INVALID_RAW = 0xcaa6

// 解析并校验遥测帧
export function decodeFrame(buf: ArrayBuffer): TelemetryFrame | null {
  if (buf.byteLength < HEADER_LEN + 1) return null

  const bytes = new Uint8Array(buf)
  if (bytes[0] !== MAGIC) return null

  const view = new DataView(buf)
  const type = bytes[2]
  const session = view.getUint16(4, true)
  const timestampMs = view.getUint32(6, true)
  const len = view.getUint16(10, true)

  if (HEADER_LEN + len + 1 > bytes.length) return null

  let xor = 0
  for (let i = 0; i < HEADER_LEN + len; i++) xor ^= bytes[i] ?? 0
  if (xor !== view.getUint8(HEADER_LEN + len)) return null

  if (type === TYPE_THERMAL && len >= THERMAL_PIXELS * 2) {
    return decodeThermal(buf, session, timestampMs)
  }
  if (type === TYPE_ENV && len >= 12) {
    return decodeEnv(buf, session, timestampMs)
  }
  return null
}

// 解析热成像负载
function decodeThermal(buf: ArrayBuffer, session: number, timestampMs: number): ThermalReading {
  const view = new DataView(buf)
  const values = new Int16Array(THERMAL_PIXELS)
  let min = Infinity
  let max = -Infinity
  let valid = 0

  for (let i = 0; i < THERMAL_PIXELS; i++) {
    const raw = view.getInt16(HEADER_LEN + i * 2, false) // 大端
    values[i] = raw
    if (raw === INVALID_RAW || raw === INVALID_RAW - 0x10000) continue
    const c = raw / 100
    if (c < min) min = c
    if (c > max) max = c
    valid++
  }

  if (valid === 0) {
    min = 0
    max = 0
  }

  return { kind: 'thermal', session, timestampMs, values, minC: min, maxC: max, validPixels: valid }
}

// 解析环境负载
function decodeEnv(buf: ArrayBuffer, session: number, timestampMs: number): EnvReading {
  const view = new DataView(buf)
  const p = HEADER_LEN

  return {
    kind: 'env',
    session,
    timestampMs,
    temperatureC: view.getInt16(p, true) / 100,
    humidityRh: view.getUint16(p + 2, true) / 100,
    gasRaw: view.getUint16(p + 4, true),
    buzzer: view.getUint8(p + 6) !== 0,
    alarmState: view.getUint8(p + 7),
    gasInvalid: view.getUint8(p + 8) !== 0,
    gasDigital: view.getUint8(p + 9) !== 0,
  }
}

/** 热成像伪彩：15~45°C 映射到 ironbow 风格色带 */
export const THERMAL_MIN_C = 15
export const THERMAL_MAX_C = 45

const STOPS: [number, [number, number, number]][] = [
  [0.0, [8, 0, 40]],
  [0.25, [110, 0, 100]],
  [0.5, [190, 50, 40]],
  [0.75, [250, 150, 30]],
  [1.0, [255, 250, 210]],
]

// 按 ironbow 色带取伪彩颜色
export function thermalColor(celsius: number): [number, number, number] {
  const t = Math.min(1, Math.max(0, (celsius - THERMAL_MIN_C) / (THERMAL_MAX_C - THERMAL_MIN_C)))

  for (let i = 1; i < STOPS.length; i++) {
    const hi = STOPS[i]!
    if (t <= hi[0]) {
      const lo = STOPS[i - 1]!
      const k = (t - lo[0]) / (hi[0] - lo[0])
      return [
        Math.round(lo[1][0] + (hi[1][0] - lo[1][0]) * k),
        Math.round(lo[1][1] + (hi[1][1] - lo[1][1]) * k),
        Math.round(lo[1][2] + (hi[1][2] - lo[1][2]) * k),
      ]
    }
  }
  return STOPS[STOPS.length - 1]![1]
}

export const THERMAL_SIZE = { cols: THERMAL_COLS, rows: THERMAL_ROWS }
