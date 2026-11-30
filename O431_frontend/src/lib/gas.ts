import type { EnvReading } from '../types'

/*
 * 与固件 src/hardware/gas/mq5.cpp 保持一致的换算：
 *   V_ADC = raw / 4095 × 3.3V
 *   V_B   = 1.5 × V_ADC      （载板 R7/R8 = 10k/20k 分压）
 *   Rs    = 20kΩ × (5 − V_B) / V_B
 *   ppm   = (22.4 / (Rs / 50kΩ))^(1 / 0.45)
 * 说明：ppm 为未标定的估算值，仅用于界面分级显示。
 */
const VREF_V = 3.3
const ADC_FULL = 4095
const DIVIDER = 1.5
const RL_OHM = 20000
const VC_V = 5
const CURVE_K = 22.4
const CURVE_B = 0.45
const R0_OHM = 50000
const MIN_VB_V = 0.02

export const GAS_WARN_PPM = 50
export const GAS_ALARM_PPM = 200

export type GasLevel = 'no-data' | 'safe' | 'warn' | 'alarm'

export interface GasReading {
  ppm: number
  raw: number
  valid: boolean
}

export function gasFromRaw(raw: number): GasReading {
  const vAdc = (raw / ADC_FULL) * VREF_V
  const vB = vAdc * DIVIDER

  if (vB < MIN_VB_V) {
    return { ppm: 0, raw, valid: false }
  }

  const rs = (RL_OHM * (VC_V - vB)) / vB
  const ratio = rs / R0_OHM
  const ppm = ratio > 0 ? Math.pow(CURVE_K / ratio, 1 / CURVE_B) : 0

  return { ppm: Math.min(20000, Math.max(0, ppm)), raw, valid: true }
}

export function gasFromEnv(env: EnvReading | null): GasReading {
  if (!env) return { ppm: 0, raw: 0, valid: false }
  return gasFromRaw(env.gasRaw)
}

export function gasLevel(gas: GasReading): GasLevel {
  if (!gas.valid) return 'no-data'
  if (gas.ppm >= GAS_ALARM_PPM) return 'alarm'
  if (gas.ppm >= GAS_WARN_PPM) return 'warn'
  return 'safe'
}
