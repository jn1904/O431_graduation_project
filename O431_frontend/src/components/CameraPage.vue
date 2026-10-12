<script setup lang="ts">
import { computed, onBeforeUnmount, onMounted, ref } from 'vue'

import MjpegPlayer from './MjpegPlayer.vue'
import { cameraApi } from '../api'
import type { CameraStatus, Recording } from '../types'

const liveUrl = ref('')
const status = ref<CameraStatus>({})
const recordings = ref<Recording[]>([])
const selected = ref<Recording | null>(null)
const recordingName = ref('')
const busy = ref(false)
const error = ref('')

let liveWs: WebSocket | null = null
let liveRetry: number | undefined
let statusTimer: number | undefined
let lastLiveUrl = ''

const online = computed(() => status.value.online === true)
const recording = computed(() => status.value.recording === true)
const fpsText = computed(() => {
  const f = status.value.fps
  return f && f > 0 ? `${f.toFixed(1)} fps` : ''
})
const recordedText = computed(() => {
  const ms = status.value.recordedMs || 0
  const frames = status.value.recordedFrames || 0
  return `${frames} 帧 / ${(ms / 1000).toFixed(1)}s`
})

function describe(e: unknown): string {
  return e instanceof Error ? e.message : String(e)
}

function showFrame(blob: Blob) {
  const url = URL.createObjectURL(blob)
  const old = lastLiveUrl
  lastLiveUrl = url
  liveUrl.value = url
  if (old) {
    window.setTimeout(() => URL.revokeObjectURL(old), 1000)
  }
}

/** 实时画面走 WebSocket 推送（后端 /api/camera/live），断线自动重连 */
function connectLive() {
  const proto = window.location.protocol === 'https:' ? 'wss' : 'ws'
  const ws = new WebSocket(`${proto}://${window.location.host}/api/camera/live`)
  ws.binaryType = 'blob'
  liveWs = ws

  ws.onmessage = (event) => {
    if (event.data instanceof Blob) {
      showFrame(event.data)
    }
  }
  ws.onclose = () => {
    if (liveWs === ws) {
      liveWs = null
      liveRetry = window.setTimeout(connectLive, 2000)
    }
  }
  ws.onerror = () => {
    ws.close()
  }
}

async function pollStatus() {
  try {
    status.value = await cameraApi.status()
  } catch (e) {
    error.value = describe(e)
  }
  statusTimer = window.setTimeout(pollStatus, 1000)
}

async function loadRecordings() {
  try {
    recordings.value = await cameraApi.listRecordings()
  } catch (e) {
    error.value = describe(e)
  }
}

async function refreshStatus() {
  try {
    status.value = await cameraApi.status()
  } catch {
    /* ignore */
  }
}

async function startRecording() {
  busy.value = true
  error.value = ''
  try {
    await cameraApi.startRecording(recordingName.value)
    recordingName.value = ''
    await refreshStatus()
  } catch (e) {
    error.value = describe(e)
  } finally {
    busy.value = false
  }
}

async function stopRecording() {
  busy.value = true
  error.value = ''
  try {
    selected.value = await cameraApi.stopRecording()
    await Promise.all([refreshStatus(), loadRecordings()])
  } catch (e) {
    error.value = describe(e)
  } finally {
    busy.value = false
  }
}

async function removeRecording(rec: Recording) {
  if (!window.confirm(`删除录像「${rec.name}」？`)) {
    return
  }
  try {
    await cameraApi.removeRecording(rec.id)
    if (selected.value?.id === rec.id) {
      selected.value = null
    }
    await loadRecordings()
  } catch (e) {
    error.value = describe(e)
  }
}

function fmtSize(bytes: number): string {
  if (bytes < 1024) return `${bytes} B`
  if (bytes < 1024 * 1024) return `${(bytes / 1024).toFixed(1)} KB`
  return `${(bytes / 1024 / 1024).toFixed(1)} MB`
}

function fmtDuration(ms: number): string {
  const s = Math.round(ms / 1000)
  return `${Math.floor(s / 60)}:${(s % 60).toString().padStart(2, '0')}`
}

onMounted(() => {
  connectLive()
  pollStatus()
  loadRecordings()
})

onBeforeUnmount(() => {
  if (liveRetry) window.clearTimeout(liveRetry)
  if (liveWs) liveWs.close()
  liveWs = null
  if (statusTimer) window.clearTimeout(statusTimer)
  if (lastLiveUrl) URL.revokeObjectURL(lastLiveUrl)
})
</script>

<template>
  <main class="page">
    <header class="head">
      <div>
        <h1>摄像头监控</h1>
        <p class="sub">ESP32-CAM &rarr; Drogon &rarr; 浏览器（录制 / 回放）</p>
      </div>
      <span class="badge" :class="online ? 'on' : 'off'">
        {{ online ? '在线' : '离线' }}<template v-if="fpsText"> · {{ fpsText }}</template>
      </span>
    </header>

    <p v-if="error" class="banner error">{{ error }}</p>

    <section class="card">
      <div class="stage">
        <img v-if="liveUrl" :src="liveUrl" alt="live" />
        <p v-else class="hint">等待摄像头画面...</p>
      </div>
      <div class="live-bar">
        <span class="dot" :class="online ? 'on' : 'off'"></span>
        <span>{{ online ? '实时画面' : '摄像头离线' }}</span>
        <span v-if="status.frameSize" class="muted">{{ status.frameSize }} B/帧</span>
        <span class="spacer"></span>
        <span v-if="recording" class="rec">● 录制中 {{ recordedText }}</span>
      </div>
      <div class="rec-controls">
        <input
          v-model="recordingName"
          placeholder="录像名称（可选）"
          :disabled="recording || busy"
        />
        <button v-if="!recording" :disabled="busy || !online" @click="startRecording">
          开始录制
        </button>
        <button v-else class="danger" :disabled="busy" @click="stopRecording">停止录制</button>
      </div>
    </section>

    <section class="card">
      <h2>录像回放</h2>
      <template v-if="selected">
        <video
          v-if="selected.format === 'mp4'"
          class="video"
          controls
          autoplay
          :src="selected.url"
        ></video>
        <MjpegPlayer v-else :recording="selected" />
      </template>
      <p v-else class="hint">从下面列表选一个录像播放。</p>
    </section>

    <section class="card">
      <div class="list-head">
        <h2>录像列表</h2>
        <button class="ghost" @click="loadRecordings">刷新</button>
      </div>
      <p v-if="recordings.length === 0" class="hint">还没有录像。</p>
      <ul v-else class="rec-list">
        <li
          v-for="rec in recordings"
          :key="rec.id"
          :class="{ active: selected?.id === rec.id }"
        >
          <div class="rec-main">
            <p class="rec-name">{{ rec.name }}</p>
            <p class="rec-meta">
              {{ fmtDuration(rec.durationMs) }} · {{ rec.frameCount }} 帧 · {{ rec.fps }} fps ·
              {{ fmtSize(rec.sizeBytes) }} · {{ rec.createdAt }}
            </p>
          </div>
          <div class="rec-actions">
            <button class="ghost" @click="selected = rec">播放</button>
            <button class="danger" @click="removeRecording(rec)">删除</button>
          </div>
        </li>
      </ul>
    </section>
  </main>
</template>

<style scoped>
.page {
  display: flex;
  flex-direction: column;
  gap: 1rem;
}

.head {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 1rem;
}

h1 {
  margin: 0;
  font-size: 1.6rem;
  color: var(--color-heading);
}

h2 {
  margin: 0;
  font-size: 1.05rem;
}

.sub {
  margin: 0.25rem 0 0;
  font-size: 0.9rem;
  opacity: 0.65;
}

.badge {
  padding: 0.3rem 0.7rem;
  border-radius: 999px;
  font-size: 0.8rem;
  white-space: nowrap;
}

.badge.on {
  background: rgba(46, 204, 113, 0.15);
  color: #2ecc71;
}

.badge.off {
  background: rgba(224, 83, 83, 0.15);
  color: #e05353;
}

.card {
  border: 1px solid var(--color-border);
  border-radius: 10px;
  padding: 1rem;
  background: var(--color-background-soft);
  display: flex;
  flex-direction: column;
  gap: 0.7rem;
}

.stage {
  display: flex;
  align-items: center;
  justify-content: center;
  min-height: 240px;
  background: #000;
  border-radius: 10px;
  overflow: hidden;
}

.stage img {
  max-width: 100%;
  max-height: 60vh;
  display: block;
}

.live-bar {
  display: flex;
  align-items: center;
  gap: 0.5rem;
  font-size: 0.85rem;
  flex-wrap: wrap;
}

.dot {
  width: 9px;
  height: 9px;
  border-radius: 50%;
  background: #888;
}

.dot.on {
  background: #2ecc71;
}

.dot.off {
  background: #e05353;
}

.muted {
  opacity: 0.55;
}

.spacer {
  flex: 1;
}

.rec {
  color: #e05353;
  font-weight: 600;
}

.rec-controls {
  display: flex;
  gap: 0.5rem;
}

.rec-controls input {
  flex: 1;
}

.list-head {
  display: flex;
  align-items: center;
  justify-content: space-between;
}

.hint {
  opacity: 0.6;
  text-align: center;
  padding: 0.8rem 0;
}

.banner.error {
  margin: 0;
  padding: 0.6rem 0.9rem;
  border-radius: 8px;
  font-size: 0.9rem;
  background: rgba(224, 83, 83, 0.12);
  color: #e05353;
}

.rec-list {
  list-style: none;
  margin: 0;
  padding: 0;
  display: flex;
  flex-direction: column;
  gap: 0.5rem;
}

.rec-list li {
  display: flex;
  align-items: center;
  gap: 0.75rem;
  padding: 0.7rem 0.85rem;
  border: 1px solid var(--color-border);
  border-radius: 8px;
}

.rec-list li.active {
  border-color: hsla(160, 100%, 37%, 1);
  background: rgba(46, 204, 113, 0.07);
}

.rec-main {
  flex: 1;
  min-width: 0;
}

.rec-name {
  margin: 0;
  font-weight: 600;
}

.rec-meta {
  margin: 0.2rem 0 0;
  font-size: 0.78rem;
  opacity: 0.6;
}

.video {
  width: 100%;
  max-height: 60vh;
  border-radius: 10px;
  background: #000;
}

.rec-actions {
  display: flex;
  gap: 0.4rem;
  flex-shrink: 0;
}
</style>
