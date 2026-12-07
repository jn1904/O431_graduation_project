<script setup lang="ts">
import EventHistoryPanel from '../components/EventHistoryPanel.vue'
import EventsPanel from '../components/EventsPanel.vue'
import { store } from '../store'
</script>

<template>
  <div class="events-page">
    <EventHistoryPanel class="history" />
    <EventsPanel class="live" :events="store.events" />
  </div>
</template>

<style scoped>
.events-page {
  display: grid;
  grid-template-columns: minmax(0, 1.7fr) minmax(0, 1fr);
  gap: 0.7rem;
  height: 100%;
  min-height: 0;
}

.history,
.live {
  min-height: 0;
}

@media (max-width: 980px) {
  .events-page {
    grid-template-columns: minmax(0, 1fr);
    grid-template-rows: minmax(0, 1.5fr) minmax(0, 1fr);
  }
}
</style>
