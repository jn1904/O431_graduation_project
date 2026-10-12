<script setup lang="ts">
import { ref } from 'vue'

import type { Task } from '../types'

const props = defineProps<{ task: Task }>()
const emit = defineEmits<{
  (e: 'toggle', task: Task): void
  (e: 'update', task: Task): void
  (e: 'remove', task: Task): void
}>()

const editing = ref(false)
const editTitle = ref('')
const editDescription = ref('')

function startEdit() {
  editing.value = true
  editTitle.value = props.task.title
  editDescription.value = props.task.description
}

function cancelEdit() {
  editing.value = false
}

function saveEdit() {
  const title = editTitle.value.trim()
  if (!title) {
    return
  }
  emit('update', {
    ...props.task,
    title,
    description: editDescription.value.trim(),
  })
  editing.value = false
}
</script>

<template>
  <li class="task" :class="{ done: task.done }">
    <template v-if="editing">
      <div class="edit-row">
        <input v-model="editTitle" maxlength="120" />
        <input v-model="editDescription" placeholder="备注" maxlength="500" />
      </div>
      <div class="actions">
        <button class="primary" @click="saveEdit">保存</button>
        <button class="ghost" @click="cancelEdit">取消</button>
      </div>
    </template>

    <template v-else>
      <label class="check">
        <input type="checkbox" :checked="task.done" @change="emit('toggle', task)" />
      </label>

      <div class="body">
        <p class="title">{{ task.title }}</p>
        <p v-if="task.description" class="desc">{{ task.description }}</p>
        <p class="meta">
          #{{ task.id }} · 创建 {{ task.createdAt }} · 更新 {{ task.updatedAt }}
        </p>
      </div>

      <div class="actions">
        <button class="ghost" @click="startEdit">编辑</button>
        <button class="danger" @click="emit('remove', task)">删除</button>
      </div>
    </template>
  </li>
</template>

<style scoped>
.task {
  display: flex;
  align-items: flex-start;
  gap: 0.75rem;
  padding: 0.85rem 1rem;
  border: 1px solid var(--color-border);
  border-radius: 10px;
  background: var(--color-background-soft);
}

.task.done .title {
  text-decoration: line-through;
  opacity: 0.55;
}

.check {
  padding-top: 0.15rem;
}

.check input {
  width: 18px;
  height: 18px;
  cursor: pointer;
}

.body {
  flex: 1;
  min-width: 0;
}

.title {
  margin: 0;
  font-weight: 600;
  word-break: break-word;
}

.desc {
  margin: 0.2rem 0 0;
  color: var(--color-text);
  opacity: 0.8;
  word-break: break-word;
}

.meta {
  margin: 0.35rem 0 0;
  font-size: 0.75rem;
  opacity: 0.5;
}

.actions {
  display: flex;
  gap: 0.4rem;
  flex-shrink: 0;
}

.edit-row {
  flex: 1;
  display: grid;
  gap: 0.4rem;
}

@media (max-width: 640px) {
  .task {
    flex-wrap: wrap;
  }

  .actions {
    width: 100%;
    justify-content: flex-end;
  }
}
</style>
