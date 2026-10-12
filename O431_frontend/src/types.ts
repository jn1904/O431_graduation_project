export interface Task {
  id: number
  title: string
  description: string
  done: boolean
  createdAt: string
  updatedAt: string
}

export type Filter = 'all' | 'active' | 'done'

export interface NewTask {
  title: string
  description: string
}

export interface Recording {
  id: number
  name: string
  file: string
  frameCount: number
  fps: number
  sizeBytes: number
  durationMs: number
  createdAt: string
  url: string
  format: 'mp4' | 'mjpeg'
}

export interface CameraStatus {
  online?: boolean
  fps?: number
  frameSize?: number
  recording?: boolean
  recordedFrames?: number
  recordedMs?: number
  recordingName?: string
  lastFrameAt?: number
  lastFrameAgoMs?: number
}
