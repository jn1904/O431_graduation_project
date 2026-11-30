<script setup lang="ts">
import { computed } from 'vue'

import type { CameraStatus } from '../types'

const props = defineProps<{
  status: CameraStatus
  wsState: 'idle' | 'open' | 'closed'
}>()

const online = computed(() => props.status.online === true)

const fpsText = computed(() => {
  const f = props.status.fps
  return f && f > 0 ? `${f.toFixed(1)} fps` : '--'
})

const frameText = computed(() => {
  const size = props.status.frameSize
  if (!size) return '--'
  return size >= 1024 ? `${(size / 1024).toFixed(1)} KB` : `${size} B`
})

const lastFrameText = computed(() => {
  const ago = props.status.lastFrameAgoMs
  if (ago === undefined || ago < 0) return '--'
  return ago < 1000 ? `${ago} ms` : `${(ago / 1000).toFixed(1)} s`
})

const wsText = computed(() => {
  if (props.wsState === 'open') return '已连接'
  if (props.wsState === 'closed') return '重连中'
  return '未连接'
})
</script>

<template>
  <section class="panel info">
    <header class="panel-head">
      <span>视频信息</span>
      <span class="badge" :class="online ? 'on' : 'off'">{{ online ? '在线' : '离线' }}</span>
    </header>
    <div class="panel-body rows">
      <div class="row"><span>分辨率</span><b>320 × 240</b></div>
      <div class="row"><span>帧率</span><b>{{ fpsText }}</b></div>
      <div class="row"><span>帧大小</span><b>{{ frameText }}</b></div>
      <div class="row"><span>最后一帧</span><b>{{ lastFrameText }}</b></div>
      <div class="row"><span>推流连接</span><b>{{ wsText }}</b></div>
      <div v-if="status.recording" class="row rec">
        <span>录制中</span>
        <b>{{ status.recordedFrames || 0 }} 帧 / {{ ((status.recordedMs || 0) / 1000).toFixed(1) }} s</b>
      </div>
    </div>
  </section>
</template>

<style scoped>
.info {
  flex: 1;
  min-height: 0;
  overflow: auto;
}

.rows {
  display: flex;
  flex-direction: column;
  gap: 0.45rem;
  font-size: 0.85rem;
}

.row {
  display: flex;
  justify-content: space-between;
  gap: 0.5rem;
}

.row span {
  opacity: 0.6;
}

.row b {
  font-variant-numeric: tabular-nums;
  text-align: right;
}

.rec b {
  color: #e05353;
}
</style>
