<script setup lang="ts">
import { computed, reactive, ref, watch } from 'vue'

import {
  refreshNow,
  saveSettings,
  setOverlay,
  setTheme,
  store,
  triggerManualAlarm,
} from '../store'
import type { ThemeMode } from '../types'

const device = computed(() => store.device)
const origin = window.location.origin

const draft = reactive({
  bodyTempLowC: store.settings.bodyTempLowC,
  bodyTempHighC: store.settings.bodyTempHighC,
  brightness: store.settings.brightness,
  theme: store.settings.theme as ThemeMode,
  gasInputMode: store.settings.gasInputMode,
  gasDoActiveLow: store.settings.gasDoActiveLow,
})

watch(
  () => store.settings,
  (s) => {
    draft.bodyTempLowC = s.bodyTempLowC
    draft.bodyTempHighC = s.bodyTempHighC
    draft.brightness = s.brightness
    draft.theme = s.theme
    draft.gasInputMode = s.gasInputMode
    draft.gasDoActiveLow = s.gasDoActiveLow
  },
  { deep: true },
)

const saving = ref(false)
const alarmBusy = ref(false)
const alarmSeconds = ref(10)
const message = ref('')

function errorText(e: unknown) {
  return e instanceof Error ? e.message : String(e)
}

// 保存并下发设备设置
async function saveDeviceSettings() {
  saving.value = true
  message.value = ''
  try {
    const res = await saveSettings({
      bodyTempLowC: Number(draft.bodyTempLowC),
      bodyTempHighC: Number(draft.bodyTempHighC),
      brightness: Number(draft.brightness),
      theme: draft.theme,
      gasInputMode: draft.gasInputMode,
      gasDoActiveLow: draft.gasDoActiveLow,
    })
    message.value = res.published
      ? '已保存并下发（等待设备回执）'
      : '已保存（设备离线，上线后自动下发）'
  } catch (e) {
    message.value = `保存失败：${errorText(e)}`
  } finally {
    saving.value = false
  }
}

// 触发/停止手动报警
async function manualAlarm(on: boolean) {
  alarmBusy.value = true
  message.value = ''
  try {
    await triggerManualAlarm(on, alarmSeconds.value)
    message.value = on ? '手动报警已下发' : '停止指令已下发'
  } catch (e) {
    message.value = `指令失败：${errorText(e)}`
  } finally {
    alarmBusy.value = false
  }
}

function themeLabel(mode: ThemeMode) {
  return mode === 'dark' ? '深色' : '浅色'
}

const debugRaw = computed(() => {
  const raw = store.env?.gasRaw
  if (raw === undefined) return '--'

  if (draft.gasInputMode === 'do') {
    const level = raw >= 3200 ? '高' : raw <= 800 ? '低' : '中间/无效'
    return `ADC ${raw} · DO ${level}`
  }
  return `ADC ${raw}`
})
</script>

<template>
  <div class="settings">
    <section class="panel">
      <header class="panel-head"><span>外观</span></header>
      <div class="panel-body">
        <div class="row">
          <div>
            <p class="label">主题</p>
            <p class="desc">影响整个界面的配色</p>
          </div>
          <div class="seg">
            <button
              v-for="mode in (['light', 'dark'] as ThemeMode[])"
              :key="mode"
              class="seg-btn"
              :class="{ active: store.theme === mode }"
              @click="setTheme(mode)"
            >
              {{ themeLabel(mode) }}
            </button>
          </div>
        </div>
      </div>
    </section>

    <section class="panel">
      <header class="panel-head"><span>监控</span></header>
      <div class="panel-body">
        <div class="row">
          <div>
            <p class="label">默认开启红外叠加</p>
            <p class="desc">实时监控页把热成像伪彩叠加到视频上</p>
          </div>
          <button
            class="switch"
            :class="{ on: store.overlay }"
            role="switch"
            :aria-checked="store.overlay"
            @click="setOverlay(!store.overlay)"
          >
            <span class="knob"></span>
          </button>
        </div>
        <div class="row">
          <div>
            <p class="label">气体报警阈值</p>
            <p class="desc">与固件、设备屏保持一致的 ppm 阈值（预估浓度）</p>
          </div>
          <div class="values">
            <span>预警 ≥ {{ store.settings.gasWarnPpm }}</span>
            <span>报警 ≥ {{ store.settings.gasAlarmPpm }}</span>
          </div>
        </div>
      </div>
    </section>

    <section class="panel">
      <header class="panel-head"><span>调试</span></header>
      <div class="panel-body">
        <div class="row">
          <div>
            <p class="label">MQ-5 输入模式</p>
            <p class="desc">
              当前板子把模块 DO 接到 PA1 时选 DO；正常 AO 模拟量接法选 AO
            </p>
          </div>
          <div class="seg">
            <button
              class="seg-btn"
              :class="{ active: draft.gasInputMode === 'ao' }"
              @click="draft.gasInputMode = 'ao'"
            >
              AO 模拟
            </button>
            <button
              class="seg-btn"
              :class="{ active: draft.gasInputMode === 'do' }"
              @click="draft.gasInputMode = 'do'"
            >
              DO 数字
            </button>
          </div>
        </div>

        <div v-if="draft.gasInputMode === 'do'" class="row">
          <div>
            <p class="label">DO 有效电平</p>
            <p class="desc">LM393 模块通常报警时拉低；不确定就保持低电平报警</p>
          </div>
          <div class="seg">
            <button
              class="seg-btn"
              :class="{ active: draft.gasDoActiveLow }"
              @click="draft.gasDoActiveLow = true"
            >
              低电平报警
            </button>
            <button
              class="seg-btn"
              :class="{ active: !draft.gasDoActiveLow }"
              @click="draft.gasDoActiveLow = false"
            >
              高电平报警
            </button>
          </div>
        </div>

        <div class="row">
          <div>
            <p class="label">当前 PA1 原始值</p>
            <p class="desc">DO 模式应接近 0（低）或满量程（高）；中间值视为接线异常</p>
          </div>
          <b class="mono">{{ debugRaw }}</b>
        </div>

        <div class="actions">
          <button class="primary" :disabled="saving" @click="saveDeviceSettings">
            {{ saving ? '保存中…' : '保存并下发' }}
          </button>
          <span class="msg">DO 模式没有 ppm，界面显示「DO 正常 / DO 报警」</span>
        </div>
      </div>
    </section>

    <section class="panel">
      <header class="panel-head"><span>设备设置</span></header>
      <div class="panel-body">
        <div class="row">
          <div>
            <p class="label">体温阈值</p>
            <p class="desc">前端告警和 STM32 屏上的「偏高 / 偏低」判定同步使用</p>
          </div>
          <div class="values">
            <label class="field">
              <span>低</span>
              <input v-model.number="draft.bodyTempLowC" class="num" type="number" step="0.1" min="30" max="45" />
            </label>
            <label class="field">
              <span>高</span>
              <input v-model.number="draft.bodyTempHighC" class="num" type="number" step="0.1" min="30" max="45" />
            </label>
            <span class="unit">°C</span>
          </div>
        </div>

        <div class="row">
          <div>
            <p class="label">屏幕亮度</p>
            <p class="desc">STM32 背光 PWM 亮度</p>
          </div>
          <div class="values brightness">
            <input v-model.number="draft.brightness" class="range" type="range" min="0" max="100" step="5" />
            <span>{{ draft.brightness }}%</span>
          </div>
        </div>

        <div class="row">
          <div>
            <p class="label">设备屏主题</p>
            <p class="desc">与浏览器主题相互独立</p>
          </div>
          <div class="seg">
            <button
              v-for="mode in (['light', 'dark'] as ThemeMode[])"
              :key="mode"
              class="seg-btn"
              :class="{ active: draft.theme === mode }"
              @click="draft.theme = mode"
            >
              {{ themeLabel(mode) }}
            </button>
          </div>
        </div>

        <div class="actions">
          <button class="primary" :disabled="saving" @click="saveDeviceSettings">
            {{ saving ? '保存中…' : '保存并下发' }}
          </button>
          <span v-if="message" class="msg">{{ message }}</span>
        </div>
      </div>
    </section>

    <section class="panel">
      <header class="panel-head"><span>手动报警</span></header>
      <div class="panel-body">
        <div class="row">
          <div>
            <p class="label">触发 STM32 蜂鸣器</p>
            <p class="desc">用于演练/测试；到点自动停止，也可手动停止</p>
          </div>
          <div class="values">
            <label class="field">
              <span>时长</span>
              <select v-model.number="alarmSeconds" class="num">
                <option :value="5">5 秒</option>
                <option :value="10">10 秒</option>
                <option :value="30">30 秒</option>
                <option :value="60">60 秒</option>
              </select>
            </label>
          </div>
        </div>
        <div class="actions">
          <button class="danger" :disabled="alarmBusy" @click="manualAlarm(true)">触发报警</button>
          <button class="ghost" :disabled="alarmBusy" @click="manualAlarm(false)">停止报警</button>
          <span v-if="device?.lastAck" class="msg mono">回执：{{ device.lastAck }}</span>
        </div>
      </div>
    </section>

    <section class="panel">
      <header class="panel-head">
        <span>数据源</span>
        <button class="ghost small" @click="refreshNow">刷新</button>
      </header>
      <div class="panel-body rows">
        <div class="row-line"><span>页面地址</span><b class="mono">{{ origin }}</b></div>
        <div class="row-line"><span>摄像头</span><b>{{ store.cameraStatus.online ? '在线' : '离线' }}</b></div>
        <div class="row-line"><span>遥测通道</span><b>{{ store.telemetryConnected ? '已连接' : '未连接' }}</b></div>
        <div class="row-line"><span>MQTT 设备</span><b>{{ device?.connected ? '在线' : '离线' }}</b></div>
        <div v-if="device" class="row-line">
          <span>Broker</span><b class="mono">{{ device.host }}:{{ device.port }} · {{ device.prefix }}</b>
        </div>
        <div v-if="device?.lastAck" class="row-line">
          <span>最近回执</span><b class="mono">{{ device.lastAck }}</b>
        </div>
      </div>
    </section>

    <section class="panel">
      <header class="panel-head"><span>关于</span></header>
      <div class="panel-body">
        <p class="desc">
          O431 老人跌倒及生命体征监测报警系统 · 前端<br />
          视频 WebSocket · 遥测 / 指令 MQTT · 热成像 32×24 伪彩叠加
        </p>
      </div>
    </section>
  </div>
</template>

<style scoped>
.settings {
  display: flex;
  flex-direction: column;
  gap: 0.7rem;
  max-width: 780px;
}

.panel-body {
  display: flex;
  flex-direction: column;
  gap: 0.9rem;
}

.row {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 1rem;
}

.label {
  margin: 0;
  font-size: 0.9rem;
  font-weight: 600;
}

.desc {
  margin: 0.15rem 0 0;
  font-size: 0.78rem;
  opacity: 0.55;
  line-height: 1.5;
}

.seg {
  display: flex;
  border: 1px solid var(--color-border);
  border-radius: 8px;
  overflow: hidden;
  flex-shrink: 0;
}

.seg-btn {
  border-radius: 0;
  background: transparent;
  color: var(--color-text);
  padding: 0.35rem 0.9rem;
  font-size: 0.82rem;
}

.seg-btn.active {
  background: hsla(160, 100%, 32%, 1);
  color: #fff;
}

.switch {
  width: 56px;
  height: 30px;
  border-radius: 999px;
  padding: 0;
  background: var(--color-background-mute);
  border: 1px solid var(--color-border);
  position: relative;
  flex-shrink: 0;
  transition: background 0.18s;
}

.switch .knob {
  position: absolute;
  top: 3px;
  left: 3px;
  width: 22px;
  height: 22px;
  border-radius: 50%;
  background: #fff;
  box-shadow: 0 1px 3px rgba(0, 0, 0, 0.3);
  transition: transform 0.18s;
}

.switch.on {
  background: hsla(160, 100%, 32%, 1);
  border-color: transparent;
}

.switch.on .knob {
  transform: translateX(26px);
}

.values {
  display: flex;
  align-items: center;
  gap: 1rem;
  font-size: 0.82rem;
  opacity: 0.9;
  flex-shrink: 0;
}

.field {
  display: flex;
  align-items: center;
  gap: 0.35rem;
}

.num {
  width: 84px;
  padding: 0.35rem 0.5rem;
  border: 1px solid var(--color-border);
  border-radius: 8px;
  background: var(--color-background-mute);
  color: var(--color-text);
  font: inherit;
  font-size: 0.82rem;
}

.range {
  width: 170px;
  accent-color: hsla(160, 100%, 32%, 1);
}

.unit {
  opacity: 0.6;
}

.brightness span {
  min-width: 3rem;
  text-align: right;
}

.actions {
  display: flex;
  align-items: center;
  gap: 0.7rem;
  flex-wrap: wrap;
}

.primary,
.danger {
  border: none;
  border-radius: 8px;
  padding: 0.45rem 1rem;
  font-size: 0.82rem;
  color: #fff;
  cursor: pointer;
}

.primary {
  background: hsla(160, 100%, 32%, 1);
}

.danger {
  background: hsla(350, 80%, 50%, 1);
}

.primary:disabled,
.danger:disabled {
  opacity: 0.5;
  cursor: default;
}

.msg {
  font-size: 0.78rem;
  opacity: 0.7;
}

.rows {
  gap: 0.5rem;
}

.row-line {
  display: flex;
  justify-content: space-between;
  gap: 1rem;
  font-size: 0.85rem;
}

.row-line span {
  opacity: 0.6;
}

.mono {
  font-family: ui-monospace, SFMono-Regular, monospace;
  font-size: 0.78rem;
}

.small {
  padding: 0.25rem 0.6rem;
  font-size: 0.78rem;
}
</style>
