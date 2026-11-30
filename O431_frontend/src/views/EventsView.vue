<script setup lang="ts">
import EventsPanel from '../components/EventsPanel.vue'
import { store } from '../store'
</script>

<template>
  <EventsPanel class="fill" :events="store.events" />
</template>

<style scoped>
.fill {
  height: 100%;
}
</style>
