<script setup lang="ts">
import { onMounted, ref } from 'vue'

import MjpegPlayer from './MjpegPlayer.vue'
import { cameraApi } from '../api'
import { store } from '../store'
import type { CameraStatus, LogEvent, Recording } from '../types'

const props = defineProps<{ status: CameraStatus }>()
const emit = defineEmits<{ log: [level: LogEvent['level'], text: string] }>()

const recordings = ref<Recording[]>([])
const selected = ref<Recording | null>(null)
const recordingName = ref('')
const busy = ref(false)
const error = ref('')

const online = () => props.status.online === true
const recording = () => props.status.recording === true

function describe(e: unknown): string {
  return e instanceof Error ? e.message : String(e)
}

// 拉取录像列表
async function loadRecordings() {
  try {
    recordings.value = await cameraApi.listRecordings()
  } catch (e) {
    error.value = describe(e)
  }
}

// 开始录制
async function startRecording() {
  busy.value = true
  error.value = ''
  try {
    await cameraApi.startRecording(recordingName.value, store.selectedDevice)
    emit('log', 'info', `开始录制${recordingName.value ? `：${recordingName.value}` : ''}`)
    recordingName.value = ''
  } catch (e) {
    error.value = describe(e)
  } finally {
    busy.value = false
  }
}

// 停止录制并选中结果
async function stopRecording() {
  busy.value = true
  error.value = ''
  try {
    selected.value = await cameraApi.stopRecording(store.selectedDevice)
    emit('log', 'info', `录制结束：${selected.value.name}（${selected.value.frameCount} 帧）`)
    await loadRecordings()
  } catch (e) {
    error.value = describe(e)
  } finally {
    busy.value = false
  }
}

// 删除录像
async function removeRecording(rec: Recording) {
  if (!window.confirm(`删除录像「${rec.name}」？`)) return
  try {
    await cameraApi.removeRecording(rec.id)
    if (selected.value?.id === rec.id) selected.value = null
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

onMounted(loadRecordings)
</script>

<template>
  <section class="panel recordings">
    <header class="panel-head">
      <span>录像与回放</span>
      <span v-if="store.selectedDevice" class="device-tag">{{ store.selectedDevice }}</span>
      <span v-if="recording()" class="rec">● 录制中</span>
    </header>

    <div class="panel-body">
      <div class="controls">
        <input
          v-model="recordingName"
          placeholder="录像名称（可选）"
          :disabled="recording() || busy"
        />
        <button v-if="!recording()" :disabled="busy || !online()" @click="startRecording">
          开始录制
        </button>
        <button v-else class="danger" :disabled="busy" @click="stopRecording">停止录制</button>
        <button class="ghost" :disabled="busy" @click="loadRecordings">刷新</button>
      </div>

      <p v-if="error" class="error">{{ error }}</p>

      <template v-if="selected">
        <div class="play-head">
          <span class="name">{{ selected.name }}</span>
          <button class="ghost" @click="selected = null">返回列表</button>
        </div>
        <video v-if="selected.format === 'mp4'" class="video" controls autoplay :src="selected.url"></video>
        <MjpegPlayer v-else :recording="selected" />
      </template>

      <template v-else>
        <p v-if="recordings.length === 0" class="hint">还没有录像。</p>
        <ul v-else class="list">
          <li v-for="rec in recordings" :key="rec.id">
            <div class="main">
              <span class="name">{{ rec.name }}</span>
              <span class="meta">
                {{ fmtDuration(rec.durationMs) }} · {{ rec.frameCount }} 帧 · {{ rec.fps }} fps ·
                {{ fmtSize(rec.sizeBytes) }}
              </span>
            </div>
            <div class="actions">
              <button class="ghost" @click="selected = rec">播放</button>
              <button class="danger" @click="removeRecording(rec)">删除</button>
            </div>
          </li>
        </ul>
      </template>
    </div>
  </section>
</template>

<style scoped>
.recordings {
  min-height: 0;
}

.panel-body {
  display: flex;
  flex-direction: column;
  gap: 0.5rem;
  min-height: 0;
  overflow: auto;
}

.controls {
  display: flex;
  gap: 0.5rem;
}

.controls input {
  flex: 1;
}

.rec {
  color: #e05353;
  font-weight: 600;
  font-size: 0.8rem;
}

.device-tag {
  margin-left: auto;
  margin-right: 0.5rem;
  font-family: ui-monospace, SFMono-Regular, monospace;
  font-size: 0.72rem;
  opacity: 0.5;
}

.error {
  margin: 0;
  color: #e05353;
  font-size: 0.82rem;
}

.hint {
  opacity: 0.55;
  text-align: center;
  margin: 0.6rem 0;
}

.list {
  list-style: none;
  margin: 0;
  padding: 0;
  display: flex;
  flex-direction: column;
  gap: 0.4rem;
}

.list li {
  display: flex;
  align-items: center;
  gap: 0.7rem;
  padding: 0.45rem 0.6rem;
  border: 1px solid var(--color-border);
  border-radius: 8px;
}

.main {
  flex: 1;
  min-width: 0;
  display: flex;
  flex-direction: column;
}

.name {
  font-weight: 600;
  font-size: 0.88rem;
}

.meta {
  font-size: 0.75rem;
  opacity: 0.55;
}

.actions {
  display: flex;
  gap: 0.35rem;
  flex-shrink: 0;
}

.play-head {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 0.6rem;
}

.video {
  width: 100%;
  max-height: 38vh;
  border-radius: 8px;
  background: #000;
}
</style>
