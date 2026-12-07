<script setup lang="ts">
import { computed, onBeforeUnmount, onMounted, ref } from 'vue'

import { gasFromEnv, gasLevel, GAS_ALARM_PPM, GAS_WARN_PPM } from '../lib/gas'
import type { GasInputMode } from '../lib/gas'
import type { DeviceStatus, EnvReading, ThermalReading } from '../types'

const props = defineProps<{
  env: EnvReading | null
  thermal: ThermalReading | null
  /* 帧到达本机的时间（墙钟）；设备帧内的时间戳是开机计时，不能直接相减 */
  envAt: number | null
  thermalAt: number | null
  device: DeviceStatus | null
  telemetryConnected: boolean
  gasMode: GasInputMode
}>()

const now = ref(Date.now())
let ticker: number | undefined

onMounted(() => {
  ticker = window.setInterval(() => {
    now.value = Date.now()
  }, 1000)
})

onBeforeUnmount(() => {
  if (ticker) window.clearInterval(ticker)
})

const digital = computed(() => props.gasMode === 'do')
const gas = computed(() => gasFromEnv(props.env, props.gasMode))
const level = computed(() => gasLevel(gas.value))

const levelText = computed(() => {
  switch (level.value) {
    case 'alarm':
      return '报警'
    case 'warn':
      return '预警'
    case 'safe':
      return '正常'
    default:
      return '无数据'
  }
})

const tempText = computed(() =>
  props.env ? `${props.env.temperatureC.toFixed(1)} °C` : '--',
)
const humidityText = computed(() =>
  props.env ? `${props.env.humidityRh.toFixed(1)} %` : '--',
)
const gasText = computed(() => {
  if (!gas.value.valid) return '--'
  if (digital.value) return level.value === 'alarm' ? 'DO 报警' : 'DO 正常'
  return `${Math.round(gas.value.ppm)} ppm`
})
const gasRawText = computed(() => {
  if (!props.env) return '--'
  return digital.value ? `ADC ${props.env.gasRaw} · DO` : `ADC ${props.env.gasRaw}`
})
const bodyText = computed(() =>
  props.thermal && props.thermal.validPixels > 0
    ? `${props.thermal.maxC.toFixed(1)} °C`
    : '--',
)
const frameAge = computed(() => {
  if (props.thermalAt === null) return '--'
  const ago = now.value - props.thermalAt
  return ago < 2000 ? '刚刚' : `${Math.round(ago / 1000)} s 前`
})

const buzzerText = computed(() => {
  if (!props.env) return '--'
  return props.env.buzzer ? '鸣响' : '静音'
})

const deviceText = computed(() => {
  if (!props.device) return '--'
  return props.device.connected ? '在线' : '离线'
})

const envStale = computed(() => {
  if (props.envAt === null) return true
  return now.value - props.envAt > 30000
})
</script>

<template>
  <section class="panel sensors">
    <header class="panel-head">
      <span>传感器信息</span>
      <span class="badge" :class="telemetryConnected ? 'on' : 'off'">
        {{ telemetryConnected ? '遥测在线' : '遥测离线' }}
      </span>
    </header>

    <div class="panel-body">
      <div class="grid">
        <div class="metric">
          <span class="label">环境温度</span>
          <b class="value">{{ tempText }}</b>
        </div>
        <div class="metric">
          <span class="label">湿度</span>
          <b class="value">{{ humidityText }}</b>
        </div>
        <div class="metric">
          <span class="label">体温初检</span>
          <b class="value">{{ bodyText }}</b>
          <span class="hint">热成像最高像素 · {{ frameAge }}</span>
        </div>
        <div class="metric">
          <span class="label">蜂鸣器</span>
          <b class="value" :class="{ alarming: env?.buzzer }">{{ buzzerText }}</b>
        </div>
      </div>

      <div class="gas" :class="level">
        <div class="gas-head">
          <span>可燃气体（MQ-5{{ digital ? '·DO' : '' }}）</span>
          <span class="pill">{{ levelText }}</span>
        </div>
        <b class="gas-value">{{ gasText }}</b>
        <div class="gas-meta">
          <span>{{ gasRawText }}</span>
          <span v-if="digital">DO 阈值由模块电位器决定</span>
          <span v-else>预警 ≥ {{ GAS_WARN_PPM }} · 报警 ≥ {{ GAS_ALARM_PPM }}</span>
        </div>
      </div>

      <div class="rows">
        <div class="row"><span>MQTT 设备</span><b>{{ deviceText }}</b></div>
        <div class="row" v-if="device?.lastAck">
          <span>最近回执</span><b class="mono">{{ device.lastAck }}</b>
        </div>
        <div class="row"><span>数据源</span><b>{{ envStale ? '无近期环境帧' : '环境帧 2 Hz' }}</b></div>
      </div>
    </div>
  </section>
</template>

<style scoped>
.sensors {
  min-height: 0;
  overflow: auto;
}

.panel-body {
  display: flex;
  flex-direction: column;
  gap: 0.8rem;
}

.grid {
  display: grid;
  grid-template-columns: 1fr 1fr;
  gap: 0.6rem;
}

.metric {
  display: flex;
  flex-direction: column;
  gap: 0.15rem;
  padding: 0.6rem 0.7rem;
  border: 1px solid var(--color-border);
  border-radius: 8px;
}

.label {
  font-size: 0.78rem;
  opacity: 0.6;
}

.value {
  font-size: 1.35rem;
  font-variant-numeric: tabular-nums;
}

.value.alarming {
  color: #e05353;
}

.hint {
  font-size: 0.72rem;
  opacity: 0.5;
}

.gas {
  border: 1px solid var(--color-border);
  border-left-width: 4px;
  border-radius: 8px;
  padding: 0.6rem 0.8rem;
  display: flex;
  flex-direction: column;
  gap: 0.3rem;
}

.gas.safe {
  border-left-color: #2ecc71;
}

.gas.warn {
  border-left-color: #f0b429;
}

.gas.alarm {
  border-left-color: #e05353;
}

.gas-head {
  display: flex;
  justify-content: space-between;
  font-size: 0.82rem;
  opacity: 0.8;
}

.pill {
  padding: 0.05rem 0.5rem;
  border-radius: 999px;
  background: var(--color-background-mute);
  font-size: 0.75rem;
}

.gas.alarm .pill {
  background: rgba(224, 83, 83, 0.16);
  color: #e05353;
}

.gas.warn .pill {
  background: rgba(240, 180, 41, 0.16);
  color: #c98f00;
}

.gas-value {
  font-size: 1.6rem;
  font-variant-numeric: tabular-nums;
}

.gas-meta {
  display: flex;
  justify-content: space-between;
  font-size: 0.74rem;
  opacity: 0.55;
}

.rows {
  display: flex;
  flex-direction: column;
  gap: 0.35rem;
  font-size: 0.82rem;
}

.row {
  display: flex;
  justify-content: space-between;
  gap: 0.5rem;
}

.row span {
  opacity: 0.6;
}

.mono {
  font-family: ui-monospace, SFMono-Regular, monospace;
  font-size: 0.76rem;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
  max-width: 60%;
}
</style>
