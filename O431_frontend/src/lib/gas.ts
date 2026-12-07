import type { EnvReading } from '../types'

// 与固件 mq5.cpp 一致的 MQ-5 换算：V_B=1.5×V_ADC，Rs=20kΩ×(5−V_B)/V_B，ppm=(22.4/(Rs/50kΩ))^(1/0.45)，仅估算分级用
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

export type GasInputMode = 'ao' | 'do'
export type GasLevel = 'no-data' | 'safe' | 'warn' | 'alarm'

export interface GasReading {
  ppm: number
  raw: number
  valid: boolean
}

// AO 原始值换算成 ppm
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

// 按输入模式换算气体读数
export function gasFromEnv(
  env: EnvReading | null,
  mode: GasInputMode = 'ao',
): GasReading {
  if (!env) return { ppm: 0, raw: 0, valid: false }
  if (env.gasInvalid) return { ppm: 0, raw: env.gasRaw, valid: false }

  if (mode === 'do') {
    // DO 模式无 ppm，固件把报警态映射为 200 ppm、预警 50 ppm、正常 0 ppm
    if (env.alarmState >= 2) return { ppm: GAS_ALARM_PPM, raw: env.gasRaw, valid: true }
    if (env.alarmState === 1) return { ppm: GAS_WARN_PPM, raw: env.gasRaw, valid: true }
    return { ppm: 0, raw: env.gasRaw, valid: true }
  }

  return gasFromRaw(env.gasRaw)
}

// 读数分级：无数据/正常/预警/报警
export function gasLevel(gas: GasReading): GasLevel {
  if (!gas.valid) return 'no-data'
  if (gas.ppm >= GAS_ALARM_PPM) return 'alarm'
  if (gas.ppm >= GAS_WARN_PPM) return 'warn'
  return 'safe'
}
