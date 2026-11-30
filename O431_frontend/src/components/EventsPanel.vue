<script setup lang="ts">
import type { LogEvent } from '../types'

defineProps<{ events: LogEvent[] }>()

function fmtTime(at: number): string {
  return new Date(at).toLocaleTimeString('zh-CN', { hour12: false })
}
</script>

<template>
  <section class="panel events">
    <header class="panel-head">
      <span>事件流</span>
      <span class="count">{{ events.length }}</span>
    </header>
    <div class="panel-body">
      <p v-if="events.length === 0" class="hint">暂无事件</p>
      <ul v-else class="list">
        <li v-for="event in events" :key="event.id" :class="event.level">
          <span class="dot"></span>
          <span class="time">{{ fmtTime(event.at) }}</span>
          <span class="text">{{ event.text }}</span>
        </li>
      </ul>
    </div>
  </section>
</template>

<style scoped>
.events {
  min-height: 0;
}

.panel-body {
  min-height: 0;
  overflow: auto;
}

.count {
  font-size: 0.78rem;
  opacity: 0.5;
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
  gap: 0.3rem;
  font-size: 0.8rem;
}

.list li {
  display: flex;
  align-items: baseline;
  gap: 0.45rem;
  padding: 0.2rem 0;
  border-bottom: 1px dashed var(--color-border);
}

.dot {
  width: 7px;
  height: 7px;
  border-radius: 50%;
  background: #2ecc71;
  flex-shrink: 0;
  transform: translateY(-1px);
}

.warn .dot {
  background: #f0b429;
}

.alarm .dot {
  background: #e05353;
}

.time {
  font-variant-numeric: tabular-nums;
  opacity: 0.5;
  flex-shrink: 0;
}

.text {
  overflow-wrap: anywhere;
}

.alarm .text {
  color: #e05353;
  font-weight: 600;
}

.warn .text {
  color: #c98f00;
}
</style>
