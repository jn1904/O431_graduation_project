<script setup lang="ts">
import SensorPanel from '../components/SensorPanel.vue'
import VideoInfoPanel from '../components/VideoInfoPanel.vue'
import VideoPanel from '../components/VideoPanel.vue'
import { setOverlay, setVisionEnabled, store } from '../store'
</script>

<template>
  <div class="monitor">
    <VideoPanel
      class="video-pane"
      :overlay="store.overlay"
      :thermal="store.thermal"
      :detections="store.visionDetections"
      :vision-enabled="store.visionEnabled"
      :vision-ms="store.visionMs"
      @ws-state="store.videoWsState = $event"
      @toggle-vision="setVisionEnabled(!store.visionEnabled)"
    />

    <aside class="side">
      <VideoInfoPanel :status="store.cameraStatus" :ws-state="store.videoWsState" />

      <section class="panel toggle">
        <header class="panel-head"><span>红外叠加</span></header>
        <div class="panel-body">
          <button
            class="switch"
            :class="{ on: store.overlay }"
            role="switch"
            :aria-checked="store.overlay"
            @click="setOverlay(!store.overlay)"
          >
            <span class="knob"></span>
          </button>
          <p class="state">{{ store.overlay ? '热成像已叠加到视频' : '叠加已关闭' }}</p>
          <p v-if="!store.thermal" class="hint">暂无热成像帧</p>
        </div>
      </section>
    </aside>

    <SensorPanel
      class="sensors-pane"
      :env="store.env"
      :thermal="store.thermal"
      :env-at="store.envAt"
      :thermal-at="store.thermalAt"
      :device="store.device"
      :telemetry-connected="store.telemetryConnected"
      :gas-mode="store.settings.gasInputMode"
    />
  </div>
</template>

<style scoped>
.monitor {
  display: grid;
  grid-template-columns: minmax(0, 2.1fr) 176px minmax(0, 1.35fr);
  grid-template-rows: minmax(0, 1fr);
  gap: 0.7rem;
  height: 100%;
  min-height: 480px;
}

.video-pane {
  grid-column: 1;
}

.side {
  grid-column: 2;
  display: flex;
  flex-direction: column;
  gap: 0.7rem;
  min-height: 0;
}

.sensors-pane {
  grid-column: 3;
}

.toggle .panel-body {
  display: flex;
  flex-direction: column;
  align-items: center;
  gap: 0.5rem;
}

.switch {
  width: 64px;
  height: 34px;
  border-radius: 999px;
  padding: 0;
  background: var(--color-background-mute);
  border: 1px solid var(--color-border);
  position: relative;
  transition: background 0.18s;
}

.switch .knob {
  position: absolute;
  top: 3px;
  left: 3px;
  width: 26px;
  height: 26px;
  border-radius: 50%;
  background: #fff;
  box-shadow: 0 1px 3px rgba(0, 0, 0, 0.3);
  transition: transform 0.18s;
}

.switch.on {
  background: hsla(160, 100%, 32%, 1);
  border-color: transparent;
}

.switch.on .knob {
  transform: translateX(30px);
}

.state {
  margin: 0;
  font-size: 0.78rem;
  text-align: center;
  opacity: 0.7;
}

.hint {
  margin: 0;
  font-size: 0.72rem;
  opacity: 0.5;
}
</style>
