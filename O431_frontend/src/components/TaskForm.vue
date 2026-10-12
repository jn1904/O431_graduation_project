<script setup lang="ts">
import { ref } from 'vue'

import type { NewTask } from '../types'

const props = defineProps<{ submitting?: boolean }>()
const emit = defineEmits<{ (e: 'submit', task: NewTask): void }>()

const title = ref('')
const description = ref('')
const error = ref('')

function onSubmit() {
  if (!title.value.trim()) {
    error.value = '标题不能为空'
    return
  }
  error.value = ''
  emit('submit', {
    title: title.value.trim(),
    description: description.value.trim(),
  })
  title.value = ''
  description.value = ''
}
</script>

<template>
  <form class="task-form" @submit.prevent="onSubmit">
    <input v-model="title" placeholder="任务标题" maxlength="120" />
    <input v-model="description" placeholder="备注（可选）" maxlength="500" />
    <button type="submit" :disabled="props.submitting">
      {{ props.submitting ? '添加中...' : '添加任务' }}
    </button>
    <p v-if="error" class="error">{{ error }}</p>
  </form>
</template>

<style scoped>
.task-form {
  display: grid;
  grid-template-columns: 1fr 1fr auto;
  gap: 0.5rem;
}

.task-form .error {
  grid-column: 1 / -1;
  color: #e05353;
  font-size: 0.85rem;
  margin: 0;
}

@media (max-width: 640px) {
  .task-form {
    grid-template-columns: 1fr;
  }
}
</style>
