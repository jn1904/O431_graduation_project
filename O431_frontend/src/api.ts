import type { CameraStatus, DeviceStatus, Recording, VisionStatus } from './types'

async function unwrap<T>(res: Response): Promise<T> {
  if (!res.ok) {
    let message = `HTTP ${res.status} ${res.statusText}`
    try {
      const body = (await res.json()) as { error?: string }
      if (body && typeof body.error === 'string') {
        message = body.error
      }
    } catch {
      /* 非 JSON 错误体，保留 HTTP 状态文本 */
    }
    throw new Error(message)
  }
  if (res.status === 204) {
    return undefined as T
  }
  return (await res.json()) as T
}

async function unwrapBlob(res: Response): Promise<Blob | null> {
  if (res.status === 204) return null
  if (!res.ok) throw new Error(`HTTP ${res.status} ${res.statusText}`)
  return res.blob()
}

export const cameraApi = {
  latestFrame(): Promise<Blob | null> {
    return fetch('/api/camera/latest', { cache: 'no-store' }).then(unwrapBlob)
  },

  status(): Promise<CameraStatus> {
    return fetch('/api/camera/status', { cache: 'no-store' }).then((r) =>
      unwrap<CameraStatus>(r),
    )
  },

  async startRecording(name: string): Promise<void> {
    const res = await fetch('/api/recordings/start', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ name }),
    })
    await unwrap<unknown>(res)
  },

  stopRecording(): Promise<Recording> {
    return fetch('/api/recordings/stop', { method: 'POST' }).then((r) => unwrap<Recording>(r))
  },

  listRecordings(): Promise<Recording[]> {
    return fetch('/api/recordings', { cache: 'no-store' }).then((r) => unwrap<Recording[]>(r))
  },

  removeRecording(id: number): Promise<void> {
    return fetch(`/api/recordings/${id}`, { method: 'DELETE' }).then((r) => unwrap<void>(r))
  },
}

export const deviceApi = {
  status(): Promise<DeviceStatus> {
    return fetch('/api/device/status', { cache: 'no-store' }).then((r) =>
      unwrap<DeviceStatus>(r),
    )
  },

  command(device: string, cmd: string): Promise<unknown> {
    return fetch('/api/device/cmd', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ device, cmd }),
    }).then((r) => unwrap<unknown>(r))
  },
}

export const visionApi = {
  status(): Promise<VisionStatus> {
    return fetch('/api/vision/status', { cache: 'no-store' }).then((r) =>
      unwrap<VisionStatus>(r),
    )
  },

  setEnabled(enabled: boolean): Promise<VisionStatus> {
    return fetch('/api/vision/enable', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ enabled }),
    }).then((r) => unwrap<VisionStatus>(r))
  },
}
