<script setup lang="ts">
import { computed, onMounted, ref } from 'vue'

import CameraPage from './components/CameraPage.vue'
import TaskForm from './components/TaskForm.vue'
import TaskItem from './components/TaskItem.vue'
import { api } from './api'
import type { Filter, NewTask, Task } from './types'

const tasks = ref<Task[]>([])
const loading = ref(false)
const submitting = ref(false)
const error = ref('')
const filter = ref<Filter>('all')
const view = ref<'tasks' | 'camera'>('tasks')

const filters: { key: Filter; label: string }[] = [
  { key: 'all', label: '全部' },
  { key: 'active', label: '未完成' },
  { key: 'done', label: '已完成' },
]

const visibleTasks = computed(() => {
  if (filter.value === 'active') return tasks.value.filter((t) => !t.done)
  if (filter.value === 'done') return tasks.value.filter((t) => t.done)
  return tasks.value
})

const stats = computed(() => {
  const done = tasks.value.filter((t) => t.done).length
  return { total: tasks.value.length, done, active: tasks.value.length - done }
})

function describe(e: unknown): string {
  return e instanceof Error ? e.message : String(e)
}

async function load() {
  loading.value = true
  error.value = ''
  try {
    tasks.value = await api.list()
  } catch (e) {
    error.value = describe(e)
  } finally {
    loading.value = false
  }
}

async function addTask(payload: NewTask) {
  submitting.value = true
  error.value = ''
  try {
    await api.create(payload.title, payload.description)
    await load()
  } catch (e) {
    error.value = describe(e)
  } finally {
    submitting.value = false
  }
}

async function toggleTask(task: Task) {
  error.value = ''
  try {
    await api.update({ ...task, done: !task.done })
    await load()
  } catch (e) {
    error.value = describe(e)
  }
}

async function saveTask(task: Task) {
  error.value = ''
  try {
    await api.update(task)
    await load()
  } catch (e) {
    error.value = describe(e)
  }
}

async function removeTask(task: Task) {
  if (!window.confirm(`确定删除「${task.title}」吗？`)) {
    return
  }
  error.value = ''
  try {
    await api.remove(task.id)
    await load()
  } catch (e) {
    error.value = describe(e)
  }
}

onMounted(load)
</script>

<template>
  <div class="app">
    <nav class="app-nav">
      <button :class="{ active: view === 'tasks' }" @click="view = 'tasks'">
        任务管理
      </button>
      <button :class="{ active: view === 'camera' }" @click="view = 'camera'">
        摄像头监控
      </button>
    </nav>

    <main v-if="view === 'tasks'" class="page">
    <header class="head">
      <div>
        <h1>O431 任务管理</h1>
        <p class="sub">Vue 3 + Vite &rarr; Drogon + SQLite（REST CRUD）</p>
      </div>
      <button class="ghost" :disabled="loading" @click="load">
        {{ loading ? '刷新中...' : '刷新' }}
      </button>
    </header>

    <section class="stats">
      <div class="stat"><span class="num">{{ stats.total }}</span><span>总计</span></div>
      <div class="stat"><span class="num">{{ stats.active }}</span><span>未完成</span></div>
      <div class="stat"><span class="num">{{ stats.done }}</span><span>已完成</span></div>
    </section>

    <TaskForm :submitting="submitting" @submit="addTask" />

    <p v-if="error" class="banner error">出错了：{{ error }}</p>

    <nav class="tabs">
      <button
        v-for="item in filters"
        :key="item.key"
        class="tab"
        :class="{ active: filter === item.key }"
        @click="filter = item.key"
      >
        {{ item.label }}
      </button>
    </nav>

    <p v-if="loading && tasks.length === 0" class="hint">加载中...</p>
    <p v-else-if="visibleTasks.length === 0" class="hint">这里还没有任务。</p>

    <ul v-else class="list">
      <TaskItem
        v-for="task in visibleTasks"
        :key="task.id"
        :task="task"
        @toggle="toggleTask"
        @update="saveTask"
        @remove="removeTask"
      />
    </ul>
    </main>
    <CameraPage v-else />
  </div>
</template>

<style scoped>
.app {
  display: flex;
  flex-direction: column;
  gap: 1rem;
}

.app-nav {
  display: flex;
  gap: 0.4rem;
  border-bottom: 1px solid var(--color-border);
  padding-bottom: 0.6rem;
}

.app-nav button {
  background: transparent;
  color: var(--color-text);
  border-color: var(--color-border);
}

.app-nav button.active {
  background: hsla(160, 100%, 32%, 1);
  color: #fff;
  border-color: transparent;
}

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

.sub {
  margin: 0.25rem 0 0;
  font-size: 0.9rem;
  opacity: 0.65;
}

.stats {
  display: grid;
  grid-template-columns: repeat(3, 1fr);
  gap: 0.75rem;
}

.stat {
  display: flex;
  flex-direction: column;
  align-items: center;
  padding: 0.75rem;
  border: 1px solid var(--color-border);
  border-radius: 10px;
  background: var(--color-background-soft);
}

.num {
  font-size: 1.5rem;
  font-weight: 700;
}

.stat span:last-child {
  font-size: 0.8rem;
  opacity: 0.65;
}

.tabs {
  display: flex;
  gap: 0.4rem;
}

.banner {
  margin: 0;
  padding: 0.6rem 0.9rem;
  border-radius: 8px;
  font-size: 0.9rem;
}

.banner.error {
  background: rgba(224, 83, 83, 0.12);
  color: #e05353;
}

.hint {
  opacity: 0.6;
  text-align: center;
  padding: 1.5rem 0;
}

.list {
  display: flex;
  flex-direction: column;
  gap: 0.6rem;
  list-style: none;
  margin: 0;
  padding: 0;
}
</style>
