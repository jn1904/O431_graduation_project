<script setup lang="ts">
import { computed, onBeforeUnmount, onMounted, ref, watch } from 'vue'

import { thermalColor, THERMAL_SIZE } from '../lib/telemetry'
import type { ThermalReading, VisionBox } from '../types'

const props = defineProps<{
  overlay: boolean
  thermal: ThermalReading | null
  detections: VisionBox[]
  visionEnabled: boolean
  visionMs: number
}>()

const emit = defineEmits<{ wsState: ['open' | 'closed']; toggleVision: [] }>()

const hasFall = computed(() => props.detections.some((d) => d.label === 'fall'))

const frameUrl = ref('')
const wsState = ref<'idle' | 'open' | 'closed'>('idle')
const frameEl = ref<HTMLDivElement | null>(null)
const canvasEl = ref<HTMLCanvasElement | null>(null)
const boxesEl = ref<HTMLCanvasElement | null>(null)

let ws: WebSocket | null = null
let retry: number | undefined
let lastUrl = ''
let resizeObserver: ResizeObserver | null = null

/* 32×24 离屏画布：先写像素，再一次放大到叠加层，交给浏览器做平滑 */
const offscreen = document.createElement('canvas')
offscreen.width = THERMAL_SIZE.cols
offscreen.height = THERMAL_SIZE.rows
const offCtx = offscreen.getContext('2d')

// 建立视频 WebSocket
function connect() {
  const proto = window.location.protocol === 'https:' ? 'wss' : 'ws'
  const socket = new WebSocket(`${proto}://${window.location.host}/api/camera/live`)
  socket.binaryType = 'blob'
  ws = socket
  wsState.value = 'idle'

  socket.onopen = () => {
    wsState.value = 'open'
    emit('wsState', 'open')
  }

  socket.onmessage = (event) => {
    if (!(event.data instanceof Blob)) return
    const url = URL.createObjectURL(event.data)
    const old = lastUrl
    lastUrl = url
    frameUrl.value = url
    if (old) window.setTimeout(() => URL.revokeObjectURL(old), 1000)
  }

  socket.onclose = () => {
    wsState.value = 'closed'
    emit('wsState', 'closed')
    if (ws === socket) {
      ws = null
      retry = window.setTimeout(connect, 2000)
    }
  }

  socket.onerror = () => socket.close()
}

/* 视频以 object-fit: contain 显示，叠加层按 4:3 内容区居中 */
// 按 4:3 计算叠加层内容区
function contentRect(canvas: HTMLCanvasElement) {
  const aspect = 4 / 3
  const scale = Math.min(canvas.width / aspect, canvas.height)
  const w = aspect * scale
  const h = scale
  return { x: (canvas.width - w) / 2, y: (canvas.height - h) / 2, w, h }
}

// 准备画布并适配 DPR
function prepare(canvas: HTMLCanvasElement): CanvasRenderingContext2D | null {
  const frame = frameEl.value
  if (!frame) return null
  const width = frame.clientWidth
  const height = frame.clientHeight
  if (width === 0 || height === 0) return null

  const dpr = window.devicePixelRatio || 1
  canvas.width = Math.round(width * dpr)
  canvas.height = Math.round(height * dpr)

  const ctx = canvas.getContext('2d')
  if (!ctx) return null
  ctx.clearRect(0, 0, canvas.width, canvas.height)
  return ctx
}

// 绘制热成像伪彩叠加
function drawThermal() {
  const canvas = canvasEl.value
  if (!canvas) return
  const ctx = prepare(canvas)
  if (!ctx) return

  const reading = props.thermal
  if (!props.overlay || !reading || !offCtx) return

  const image = offCtx.createImageData(THERMAL_SIZE.cols, THERMAL_SIZE.rows)
  const invalidSigned = 0xcaa6 - 0x10000

  for (let i = 0; i < reading.values.length; i++) {
    const raw = reading.values[i] ?? invalidSigned
    const o = i * 4
    if (raw === invalidSigned || raw === 0xcaa6) {
      image.data[o + 3] = 0
      continue
    }
    const [r, g, b] = thermalColor(raw / 100)
    image.data[o] = r
    image.data[o + 1] = g
    image.data[o + 2] = b
    image.data[o + 3] = Math.round(0.62 * 255)
  }

  offCtx.putImageData(image, 0, 0)

  const rect = contentRect(canvas)
  ctx.imageSmoothingEnabled = true
  ctx.drawImage(offscreen, rect.x, rect.y, rect.w, rect.h)
}

function colorFor(label: string): string {
  if (label === 'fall') return '#e05353'
  if (label === 'laying') return '#f0b429'
  return '#2ecc71'
}

// 绘制 YOLO 检测框
function drawDetections() {
  const canvas = boxesEl.value
  if (!canvas) return
  const ctx = prepare(canvas)
  if (!ctx) return

  if (!props.visionEnabled || props.detections.length === 0) return

  const dpr = window.devicePixelRatio || 1
  const rect = contentRect(canvas)

  for (const det of props.detections) {
    const [x1, y1, x2, y2] = det.box
    const x = rect.x + x1 * rect.w
    const y = rect.y + y1 * rect.h
    const w = Math.max(1, (x2 - x1) * rect.w)
    const h = Math.max(1, (y2 - y1) * rect.h)
    const color = colorFor(det.label)

    ctx.strokeStyle = color
    ctx.lineWidth = 2 * dpr
    ctx.strokeRect(x, y, w, h)

    const text = `${det.label} ${Math.round(det.conf * 100)}%`
    ctx.font = `${12 * dpr}px system-ui, sans-serif`
    const pad = 4 * dpr
    const tw = ctx.measureText(text).width + pad * 2
    const th = 16 * dpr
    const ty = y - th < rect.y ? y : y - th

    ctx.fillStyle = color
    ctx.fillRect(x, ty, tw, th)
    ctx.fillStyle = '#0b0b0b'
    ctx.fillText(text, x + pad, ty + 12 * dpr)
  }
}

// 重绘热成像与检测框
function redraw() {
  drawThermal()
  drawDetections()
}

watch(() => props.thermal, drawThermal)
watch(() => props.overlay, drawThermal)
watch([() => props.detections, () => props.visionEnabled], drawDetections)

onMounted(() => {
  connect()
  if (frameEl.value) {
    resizeObserver = new ResizeObserver(() => redraw())
    resizeObserver.observe(frameEl.value)
  }
})

onBeforeUnmount(() => {
  if (retry) window.clearTimeout(retry)
  if (ws) ws.close()
  ws = null
  if (lastUrl) URL.revokeObjectURL(lastUrl)
  resizeObserver?.disconnect()
})
</script>

<template>
  <section class="panel video">
    <header class="panel-head">
      <span>实时视频</span>
      <div class="head-right">
        <span class="tag" :class="wsState">{{ wsState === 'open' ? '推流中' : '等待画面' }}</span>
        <span class="sep"></span>
        <span class="vision-label">YOLO</span>
        <button
          class="mini-switch"
          :class="{ on: visionEnabled }"
          role="switch"
          :aria-checked="visionEnabled"
          :title="visionEnabled ? '关闭检测' : '开启检测'"
          @click="emit('toggleVision')"
        >
          <span class="knob"></span>
        </button>
        <span v-if="visionEnabled && hasFall" class="fall-alert">跌倒</span>
        <span v-if="visionEnabled" class="vision-stat">
          {{ detections.length }} 目标 · {{ Math.round(visionMs) }}ms
        </span>
      </div>
    </header>
    <div class="stage">
      <div ref="frameEl" class="frame">
        <img v-if="frameUrl" :src="frameUrl" alt="live" />
        <div v-else class="placeholder">等待摄像头画面…</div>
        <canvas ref="canvasEl" class="overlay"></canvas>
        <canvas ref="boxesEl" class="overlay boxes"></canvas>
      </div>
    </div>
  </section>
</template>

<style scoped>
.video {
  min-height: 0;
}

.head-right {
  display: flex;
  align-items: center;
  gap: 0.45rem;
  font-weight: 400;
}

.sep {
  width: 1px;
  height: 14px;
  background: var(--color-border);
}

.vision-label {
  font-size: 0.75rem;
  opacity: 0.6;
}

.mini-switch {
  width: 40px;
  height: 22px;
  border-radius: 999px;
  padding: 0;
  background: var(--color-background-mute);
  border: 1px solid var(--color-border);
  position: relative;
  transition: background 0.18s;
}

.mini-switch .knob {
  position: absolute;
  top: 2px;
  left: 2px;
  width: 16px;
  height: 16px;
  border-radius: 50%;
  background: #fff;
  box-shadow: 0 1px 2px rgba(0, 0, 0, 0.3);
  transition: transform 0.18s;
}

.mini-switch.on {
  background: hsla(160, 100%, 32%, 1);
  border-color: transparent;
}

.mini-switch.on .knob {
  transform: translateX(18px);
}

.vision-stat {
  font-size: 0.75rem;
  opacity: 0.6;
  white-space: nowrap;
}

.stage {
  flex: 1;
  min-height: 0;
  display: flex;
  align-items: center;
  justify-content: center;
  background: #000;
  overflow: hidden;
}

.frame {
  position: relative;
  width: 100%;
  height: 100%;
  display: flex;
  align-items: center;
  justify-content: center;
  line-height: 0;
}

.frame img {
  display: block;
  width: 100%;
  height: 100%;
  object-fit: contain;
}

.placeholder {
  line-height: 1.6;
  color: #888;
  font-size: 0.9rem;
  padding: 4rem 2rem;
}

.overlay {
  position: absolute;
  inset: 0;
  width: 100%;
  height: 100%;
  pointer-events: none;
}

.tag {
  font-size: 0.78rem;
  opacity: 0.7;
}

.tag.open {
  color: #2ecc71;
  opacity: 1;
}

.fall-alert {
  color: #fff;
  background: #e05353;
  border-radius: 999px;
  padding: 0.08rem 0.5rem;
  font-size: 0.72rem;
  font-weight: 700;
  letter-spacing: 0.04em;
  animation: fallPulse 1s ease-in-out infinite;
}

@keyframes fallPulse {
  50% {
    opacity: 0.55;
  }
}
</style>
