<script setup lang="ts">
import { computed, onBeforeUnmount, onMounted, ref } from 'vue'

import AppIcon from './components/AppIcon.vue'
import EventsView from './views/EventsView.vue'
import MonitorView from './views/MonitorView.vue'
import RecordingsView from './views/RecordingsView.vue'
import SettingsView from './views/SettingsView.vue'
import {
  refreshNow,
  selectDevice,
  startMonitor,
  stopMonitor,
  store,
  toggleTheme,
} from './store'

type ViewKey = 'monitor' | 'recordings' | 'events' | 'settings'

const view = ref<ViewKey>('monitor')
const now = ref(new Date())

const navItems: { key: ViewKey; label: string; icon: 'monitor' | 'film' | 'bell' }[] = [
  { key: 'monitor', label: '实时监控', icon: 'monitor' },
  { key: 'recordings', label: '录像回放', icon: 'film' },
  { key: 'events', label: '事件日志', icon: 'bell' },
]

const titles: Record<ViewKey, string> = {
  monitor: '实时监控',
  recordings: '录像回放',
  events: '事件日志',
  settings: '设置',
}

const clock = computed(() => now.value.toLocaleTimeString('zh-CN', { hour12: false }))
const today = computed(() => now.value.toLocaleDateString('zh-CN', { month: '2-digit', day: '2-digit' }))
const themeIcon = computed(() => (store.theme === 'dark' ? 'moon' : 'sun'))
const selectedMissing = computed(
  () =>
    store.selectedDevice !== '' &&
    !store.devices.some((device) => device.id === store.selectedDevice),
)

let timer: number | undefined

// 切换全屏
function toggleFullscreen() {
  if (document.fullscreenElement) {
    void document.exitFullscreen()
  } else {
    void document.documentElement.requestFullscreen()
  }
}

function onDeviceChange(event: Event) {
  selectDevice((event.target as HTMLSelectElement).value)
}

onMounted(() => {
  startMonitor()
  timer = window.setInterval(() => {
    now.value = new Date()
  }, 1000)
})

onBeforeUnmount(() => {
  stopMonitor()
  if (timer) window.clearInterval(timer)
})
</script>

<template>
  <div class="shell">
    <aside class="sidebar">
      <div class="brand">
        <span class="logo">O431</span>
        <span class="brand-sub">生命体征监测</span>
      </div>

      <div class="device-picker">
        <span class="device-label">设备</span>
        <select :value="store.selectedDevice" @change="onDeviceChange">
          <option v-if="store.devices.length === 0" value="">暂无设备</option>
          <option v-if="selectedMissing" :value="store.selectedDevice">
            {{ store.selectedDevice }} · 未发现
          </option>
          <option v-for="d in store.devices" :key="d.id" :value="d.id">
            {{ d.id }} · {{ d.online ? '在线' : '离线' }}
          </option>
        </select>
      </div>

      <nav class="nav">
        <button
          v-for="item in navItems"
          :key="item.key"
          class="nav-item"
          :class="{ active: view === item.key }"
          @click="view = item.key"
        >
          <AppIcon :name="item.icon" />
          <span>{{ item.label }}</span>
        </button>
      </nav>

      <div class="bottom">
        <div class="toolbar">
          <button class="tool-btn" title="刷新状态" @click="refreshNow">
            <AppIcon name="refresh" />
          </button>
          <button
            class="tool-btn"
            :title="store.theme === 'dark' ? '切换浅色' : '切换深色'"
            @click="toggleTheme"
          >
            <AppIcon :name="themeIcon" />
          </button>
          <button class="tool-btn" title="全屏" @click="toggleFullscreen">
            <AppIcon name="fullscreen" />
          </button>
        </div>

        <button class="nav-item settings-row" :class="{ active: view === 'settings' }" @click="view = 'settings'">
          <AppIcon name="settings" />
          <span>设置</span>
        </button>
      </div>
    </aside>

    <div class="main">
      <header class="main-head">
        <h1>{{ titles[view] }}</h1>
        <div class="clock">
          <span class="date">{{ today }}</span>
          <span>{{ clock }}</span>
        </div>
      </header>

      <main class="main-body">
        <MonitorView v-if="view === 'monitor'" />
        <RecordingsView v-else-if="view === 'recordings'" />
        <EventsView v-else-if="view === 'events'" />
        <SettingsView v-else />
      </main>
    </div>
  </div>
</template>

<style scoped>
.shell {
  display: grid;
  grid-template-columns: 212px minmax(0, 1fr);
  height: 100vh;
}

.sidebar {
  display: flex;
  flex-direction: column;
  min-height: 0;
  border-right: 1px solid var(--color-border);
  background: var(--color-background-soft);
}

.brand {
  display: flex;
  align-items: baseline;
  gap: 0.45rem;
  padding: 0.95rem 0.9rem 0.6rem;
}

.device-picker {
  display: flex;
  flex-direction: column;
  gap: 0.25rem;
  padding: 0 0.9rem 0.5rem;
}

.device-label {
  font-size: 0.68rem;
  opacity: 0.5;
  letter-spacing: 0.08em;
}

.device-picker select {
  width: 100%;
  padding: 0.3rem 0.4rem;
  border-radius: 7px;
  border: 1px solid var(--color-border);
  background: var(--color-background-mute);
  color: var(--color-text);
  font-size: 0.78rem;
}

.logo {
  font-size: 1.15rem;
  font-weight: 800;
  letter-spacing: 0.06em;
  color: hsla(160, 100%, 34%, 1);
}

.brand-sub {
  font-size: 0.76rem;
  opacity: 0.55;
}

.nav {
  flex: 1;
  min-height: 0;
  overflow: auto;
  display: flex;
  flex-direction: column;
  gap: 2px;
  padding: 0.35rem 0.5rem;
}

.nav-item {
  display: flex;
  align-items: center;
  gap: 0.6rem;
  width: 100%;
  padding: 0.52rem 0.6rem;
  border: 1px solid transparent;
  border-radius: 8px;
  background: transparent;
  color: var(--color-text);
  font-size: 0.88rem;
  text-align: left;
}

.nav-item:hover:not(:disabled) {
  background: var(--color-background-mute);
}

.nav-item.active {
  background: rgba(46, 204, 113, 0.14);
  color: var(--color-heading);
  font-weight: 600;
}

.bottom {
  border-top: 1px solid var(--color-border);
  padding: 0.5rem 0.5rem 0.6rem;
  display: flex;
  flex-direction: column;
  gap: 0.35rem;
}

.toolbar {
  display: flex;
  gap: 0.15rem;
  padding: 0 0.15rem;
}

.tool-btn {
  width: 34px;
  height: 34px;
  padding: 0;
  display: grid;
  place-items: center;
  border-radius: 8px;
  background: transparent;
  border: 1px solid transparent;
  color: var(--color-text);
}

.tool-btn:hover:not(:disabled) {
  background: var(--color-background-mute);
}

.settings-row {
  width: 100%;
}

.main {
  display: flex;
  flex-direction: column;
  min-width: 0;
  min-height: 0;
}

.main-head {
  height: 52px;
  flex-shrink: 0;
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 1rem;
  padding: 0 1rem;
  border-bottom: 1px solid var(--color-border);
}

.main-head h1 {
  margin: 0;
  font-size: 1.02rem;
  font-weight: 600;
  color: var(--color-heading);
}

.clock {
  display: flex;
  gap: 0.6rem;
  font-variant-numeric: tabular-nums;
  font-size: 0.88rem;
}

.date {
  opacity: 0.5;
}

.main-body {
  flex: 1;
  min-height: 0;
  padding: 0.8rem;
  overflow: auto;
}
</style>
