<script setup lang="ts">
import RecordingsPanel from '../components/RecordingsPanel.vue'
import { addEvent, store } from '../store'
</script>

<template>
  <RecordingsPanel
    class="fill"
    :status="store.cameraStatus"
    @log="(level, text) => addEvent(level, text)"
  />
</template>

<style scoped>
.fill {
  height: 100%;
}
</style>
