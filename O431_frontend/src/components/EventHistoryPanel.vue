<script setup lang="ts">
import { onBeforeUnmount, onMounted, ref } from 'vue'

import { eventsApi } from '../api'
import type { AlarmEvent } from '../types'

type Filter = '' | 'fall' | 'gas'

const events = ref<AlarmEvent[]>([])
const filter = ref<Filter>('')
const loading = ref(false)
const error = ref('')
let timer: number | undefined

function describe(e: unknown): string {
  return e instanceof Error ? e.message : String(e)
}

// 拉取事件列表
async function load() {
  loading.value = true
  try {
    events.value = await eventsApi.list(100, filter.value || undefined)
    error.value = ''
  } catch (e) {
    error.value = describe(e)
  } finally {
    loading.value = false
  }
}

function setFilter(next: Filter) {
  filter.value = next
  void load()
}

function typeLabel(type: string) {
  if (type === 'fall') return '跌倒'
  if (type === 'gas') return '气体/手动'
  return type
}

function levelLabel(level: string) {
  if (level === 'alarm') return '报警'
  if (level === 'warn') return '预警'
  return level
}

function timeText(ms: number) {
  return new Date(ms).toLocaleString('zh-CN', { hour12: false })
}

function duration(ev: AlarmEvent) {
  if (!ev.endedAtMs) return '进行中'
  const s = Math.max(0, Math.round((ev.endedAtMs - ev.startedAtMs) / 1000))
  return `${Math.floor(s / 60)}:${String(s % 60).padStart(2, '0')}`
}

// 汇总检测框标签与置信度
function detectionText(ev: AlarmEvent) {
  const dets = ev.detail?.detections ?? []
  if (dets.length === 0) return ''

  const picked = dets
    .filter((d) => d.label === 'fall' || d.label === 'laying' || d.label === 'standing')
    .slice(0, 4)

  if (picked.length === 0) return `${dets.length} 个检测框`
  return picked.map((d) => `${d.label} ${Math.round(d.conf * 100)}%`).join(' · ')
}

// 删除事件并刷新
async function remove(ev: AlarmEvent) {
  if (!window.confirm(`删除事件 #${ev.id} 及其关联快照/录像？`)) return
  try {
    await eventsApi.remove(ev.id)
    await load()
  } catch (e) {
    error.value = describe(e)
  }
}

onMounted(() => {
  void load()
  timer = window.setInterval(load, 5000)
})

onBeforeUnmount(() => {
  if (timer) window.clearInterval(timer)
})
</script>

<template>
  <section class="panel history">
    <header class="panel-head">
      <span>事件记录</span>
      <div class="head-right">
        <div class="filters">
          <button class="filter" :class="{ active: filter === '' }" @click="setFilter('')">
            全部
          </button>
          <button class="filter" :class="{ active: filter === 'fall' }" @click="setFilter('fall')">
            跌倒
          </button>
          <button class="filter" :class="{ active: filter === 'gas' }" @click="setFilter('gas')">
            气体/手动
          </button>
        </div>
        <button class="ghost small" :disabled="loading" @click="load">
          {{ loading ? '刷新中…' : '刷新' }}
        </button>
      </div>
    </header>

    <div class="panel-body">
      <p v-if="error" class="error">{{ error }}</p>
      <p v-if="events.length === 0 && !loading" class="hint">暂无事件记录</p>

      <ul v-else class="event-list">
        <li v-for="ev in events" :key="ev.id" class="event" :class="ev.level">
          <a
            v-if="ev.snapshotUrl"
            class="thumb"
            :href="ev.snapshotUrl"
            target="_blank"
            rel="noopener"
          >
            <img :src="ev.snapshotUrl" :alt="`event ${ev.id}`" loading="lazy" />
          </a>
          <div v-else class="thumb empty">无快照</div>

          <div class="main">
            <div class="row">
              <span class="type">{{ typeLabel(ev.type) }}</span>
              <span class="level" :class="ev.level">{{ levelLabel(ev.level) }}</span>
              <span v-if="ev.ongoing" class="ongoing">进行中</span>
              <time class="time">{{ timeText(ev.startedAtMs) }}</time>
            </div>

            <div class="meta">
              持续 {{ duration(ev) }} · 温度 {{ ev.temp.toFixed(1) }} °C · 湿度
              {{ ev.humidity.toFixed(1) }} %
              <span v-if="ev.type === 'gas'"> · 气体 ADC {{ ev.gasRaw }}</span>
              <span v-if="ev.detail?.frames"> · {{ ev.detail.frames }} 帧</span>
              <span v-if="ev.detail?.maxConf">
                · 最高置信度 {{ Math.round(ev.detail.maxConf * 100) }}%
              </span>
            </div>

            <div v-if="detectionText(ev)" class="detections">{{ detectionText(ev) }}</div>

            <div class="links">
              <a v-if="ev.snapshotUrl" :href="ev.snapshotUrl" target="_blank" rel="noopener">
                相机快照
              </a>
              <a v-if="ev.thermalUrl" :href="ev.thermalUrl" target="_blank" rel="noopener">
                热成像
              </a>
              <button class="link danger" @click="remove(ev)">删除</button>
            </div>
          </div>
        </li>
      </ul>
    </div>
  </section>
</template>

<style scoped>
.history {
  min-height: 0;
  display: flex;
  flex-direction: column;
}

.panel-body {
  min-height: 0;
  overflow: auto;
  display: flex;
  flex-direction: column;
  gap: 0.5rem;
}

.head-right {
  display: flex;
  align-items: center;
  gap: 0.6rem;
}

.filters {
  display: flex;
  border: 1px solid var(--color-border);
  border-radius: 8px;
  overflow: hidden;
}

.filter {
  border-radius: 0;
  background: transparent;
  color: var(--color-text);
  padding: 0.25rem 0.6rem;
  font-size: 0.75rem;
}

.filter.active {
  background: hsla(160, 100%, 32%, 1);
  color: #fff;
}

.error {
  margin: 0;
  color: #e05353;
  font-size: 0.8rem;
}

.hint {
  opacity: 0.55;
  text-align: center;
  margin: 0.8rem 0;
}

.event-list {
  list-style: none;
  margin: 0;
  padding: 0;
  display: flex;
  flex-direction: column;
  gap: 0.45rem;
}

.event {
  display: flex;
  gap: 0.65rem;
  padding: 0.55rem;
  border: 1px solid var(--color-border);
  border-radius: 10px;
  background: var(--color-background-mute);
}

.event.alarm {
  border-color: rgba(224, 83, 83, 0.45);
}

.thumb {
  flex-shrink: 0;
  width: 92px;
  height: 69px;
  border-radius: 7px;
  overflow: hidden;
  background: rgba(0, 0, 0, 0.08);
  display: flex;
  align-items: center;
  justify-content: center;
}

.thumb img {
  width: 100%;
  height: 100%;
  object-fit: cover;
}

.thumb.empty {
  font-size: 0.68rem;
  opacity: 0.45;
}

.main {
  min-width: 0;
  flex: 1;
  display: flex;
  flex-direction: column;
  gap: 0.2rem;
}

.row {
  display: flex;
  align-items: center;
  gap: 0.45rem;
  flex-wrap: wrap;
}

.type {
  font-weight: 700;
  font-size: 0.88rem;
}

.level,
.ongoing {
  font-size: 0.7rem;
  padding: 0.05rem 0.35rem;
  border-radius: 999px;
  border: 1px solid var(--color-border);
}

.level.alarm {
  color: #e05353;
  border-color: rgba(224, 83, 83, 0.5);
}

.level.warn {
  color: #d9961f;
  border-color: rgba(217, 150, 31, 0.5);
}

.ongoing {
  color: #2ecc71;
  border-color: rgba(46, 204, 113, 0.5);
}

.time {
  margin-left: auto;
  font-size: 0.72rem;
  opacity: 0.55;
  font-variant-numeric: tabular-nums;
}

.meta,
.detections {
  font-size: 0.75rem;
  opacity: 0.65;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.detections {
  color: #d9961f;
  opacity: 0.9;
}

.links {
  display: flex;
  gap: 0.7rem;
  font-size: 0.75rem;
}

.links a {
  color: var(--color-text);
  opacity: 0.75;
  text-decoration: underline;
}

.link {
  border: none;
  background: transparent;
  padding: 0;
  font: inherit;
  color: inherit;
  opacity: 0.75;
  cursor: pointer;
}

.link.danger {
  color: #e05353;
}

.small {
  padding: 0.25rem 0.6rem;
  font-size: 0.75rem;
}
</style>
