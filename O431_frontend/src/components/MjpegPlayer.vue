<script setup lang="ts">
import { computed, onBeforeUnmount, ref, watch } from 'vue'

import type { Recording } from '../types'

const props = defineProps<{ recording: Recording }>()

const frames = ref<Uint8Array[]>([])
const current = ref(0)
const playing = ref(false)
const loading = ref(false)
const error = ref('')
const imgEl = ref<HTMLImageElement | null>(null)

const pendingUrls = new Set<string>()
let rafId: number | undefined
let renderedIndex = -1

const fps = computed(() => Math.max(1, props.recording.fps || 30))
const total = computed(() => frames.value.length)
const currentSec = computed(() => current.value / fps.value)
const totalSec = computed(() => total.value / fps.value)

function fmt(sec: number): string {
  const m = Math.floor(sec / 60)
  const s = Math.floor(sec % 60)
  return `${m}:${s.toString().padStart(2, '0')}`
}

/** 把 .mjpeg（连续 JPEG）拆成单帧：SOI=FF D8，EOI=FF D9 */
function parseMjpeg(buffer: ArrayBuffer): Uint8Array[] {
  const bytes = new Uint8Array(buffer)
  const out: Uint8Array[] = []
  let i = 0
  while (i + 1 < bytes.length) {
    if (bytes[i] === 0xff && bytes[i + 1] === 0xd8) {
      let j = i + 2
      while (j + 1 < bytes.length && !(bytes[j] === 0xff && bytes[j + 1] === 0xd9)) {
        j++
      }
      if (j + 1 < bytes.length) {
        out.push(bytes.slice(i, j + 2))
        i = j + 2
        continue
      }
    }
    i++
  }
  return out
}

// 把当前帧画到 img 元素
function render(force = false) {
  const img = imgEl.value
  const frame = frames.value[current.value]
  if (!img || !frame) return
  if (!force && current.value === renderedIndex) return
  renderedIndex = current.value

  const url = URL.createObjectURL(new Blob([frame as unknown as BlobPart], { type: 'image/jpeg' }))
  pendingUrls.add(url)
  img.onload = () => {
    URL.revokeObjectURL(url)
    pendingUrls.delete(url)
  }
  img.src = url
}

// 拉取录像并拆帧
async function load() {
  pause()
  loading.value = true
  error.value = ''
  frames.value = []
  current.value = 0
  renderedIndex = -1

  try {
    const res = await fetch(props.recording.url, { cache: 'no-store' })
    if (!res.ok) {
      throw new Error(`HTTP ${res.status}`)
    }
    const framesParsed = parseMjpeg(await res.arrayBuffer())
    if (framesParsed.length === 0) {
      throw new Error('没有解析到视频帧')
    }
    frames.value = framesParsed
    render(true)
  } catch (e) {
    error.value = e instanceof Error ? e.message : String(e)
  } finally {
    loading.value = false
  }
}

// 按帧率播放
function play() {
  if (playing.value || total.value === 0) return
  playing.value = true

  let last = performance.now()
  let acc = 0
  const interval = 1000 / fps.value

  const step = (now: number) => {
    if (!playing.value) return
    acc += now - last
    last = now
    while (acc >= interval) {
      acc -= interval
      current.value = (current.value + 1) % total.value
    }
    render()
    rafId = requestAnimationFrame(step)
  }
  rafId = requestAnimationFrame(step)
}

// 暂停播放并取消动画帧
function pause() {
  playing.value = false
  if (rafId !== undefined) {
    cancelAnimationFrame(rafId)
    rafId = undefined
  }
}

function toggle() {
  if (playing.value) {
    pause()
  } else {
    play()
  }
}

// 跳转到指定帧
function seek(event: Event) {
  current.value = Number((event.target as HTMLInputElement).value)
  render(true)
}

watch(() => props.recording.id, load)

onBeforeUnmount(() => {
  pause()
  for (const url of pendingUrls) {
    URL.revokeObjectURL(url)
  }
  pendingUrls.clear()
})

load()
</script>

<template>
  <div class="player">
    <div class="stage">
      <img v-show="!loading && !error" ref="imgEl" alt="recording" />
      <p v-if="loading" class="hint">加载录像中...</p>
      <p v-else-if="error" class="error">{{ error }}</p>
    </div>

    <div class="controls">
      <button class="ghost" :disabled="loading || total === 0" @click="toggle">
        {{ playing ? '暂停' : '播放' }}
      </button>
      <input
        class="seek"
        type="range"
        min="0"
        :max="Math.max(0, total - 1)"
        :value="current"
        :disabled="loading || total === 0"
        @input="seek"
      />
      <span class="time">{{ fmt(currentSec) }} / {{ fmt(totalSec) }}</span>
      <span class="meta">{{ total }} 帧 · {{ fps }} fps</span>
    </div>
  </div>
</template>

<style scoped>
.player {
  display: flex;
  flex-direction: column;
  gap: 0.6rem;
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
  image-rendering: auto;
}

.controls {
  display: flex;
  align-items: center;
  gap: 0.6rem;
  flex-wrap: wrap;
}

.seek {
  flex: 1;
  min-width: 120px;
}

.time {
  font-variant-numeric: tabular-nums;
  font-size: 0.85rem;
}

.meta {
  font-size: 0.8rem;
  opacity: 0.6;
}

.hint,
.error {
  color: #ddd;
  font-size: 0.9rem;
}

.error {
  color: #ff8080;
}
</style>
