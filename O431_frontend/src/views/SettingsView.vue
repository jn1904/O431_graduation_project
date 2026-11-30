<script setup lang="ts">
import { computed } from 'vue'

import { GAS_ALARM_PPM, GAS_WARN_PPM } from '../lib/gas'
import { refreshNow, setOverlay, setTheme, store } from '../store'
import type { ThemeMode } from '../types'

const device = computed(() => store.device)
const origin = window.location.origin

function themeLabel(mode: ThemeMode) {
  return mode === 'dark' ? '深色' : '浅色'
}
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
            <span>预警 ≥ {{ GAS_WARN_PPM }}</span>
            <span>报警 ≥ {{ GAS_ALARM_PPM }}</span>
          </div>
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
  gap: 1rem;
  font-size: 0.82rem;
  opacity: 0.8;
  flex-shrink: 0;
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
