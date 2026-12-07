import type {
  AlarmEvent,
  CameraStatus,
  DeviceInfo,
  DeviceStatus,
  Recording,
  Settings,
  VisionStatus,
} from './types'

// 把 device 拼进查询串，无设备时原样返回
function withDevice(path: string, device?: string): string {
  if (!device) return path
  const sep = path.includes('?') ? '&' : '?'
  return `${path}${sep}device=${encodeURIComponent(device)}`
}

// 读取 JSON 响应，非 2xx 时抛错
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

// 读取二进制响应，204 返回 null
async function unwrapBlob(res: Response): Promise<Blob | null> {
  if (res.status === 204) return null
  if (!res.ok) throw new Error(`HTTP ${res.status} ${res.statusText}`)
  return res.blob()
}

export const cameraApi = {
  latestFrame(device?: string): Promise<Blob | null> {
    return fetch(withDevice('/api/camera/latest', device), { cache: 'no-store' }).then(
      unwrapBlob,
    )
  },

  status(device?: string): Promise<CameraStatus> {
    return fetch(withDevice('/api/camera/status', device), { cache: 'no-store' }).then((r) =>
      unwrap<CameraStatus>(r),
    )
  },

  async startRecording(name: string, device?: string): Promise<void> {
    const res = await fetch(withDevice('/api/recordings/start', device), {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ name }),
    })
    await unwrap<unknown>(res)
  },

  stopRecording(device?: string): Promise<Recording> {
    return fetch(withDevice('/api/recordings/stop', device), { method: 'POST' }).then((r) =>
      unwrap<Recording>(r),
    )
  },

  listRecordings(): Promise<Recording[]> {
    return fetch('/api/recordings', { cache: 'no-store' }).then((r) => unwrap<Recording[]>(r))
  },

  removeRecording(id: number): Promise<void> {
    return fetch(`/api/recordings/${id}`, { method: 'DELETE' }).then((r) => unwrap<void>(r))
  },
}

export const devicesApi = {
  list(): Promise<DeviceInfo[]> {
    return fetch('/api/devices', { cache: 'no-store' }).then((r) => unwrap<DeviceInfo[]>(r))
  },
}

export const deviceApi = {
  status(device?: string): Promise<DeviceStatus> {
    return fetch(withDevice('/api/device/status', device), { cache: 'no-store' }).then((r) =>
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

  alarm(device: string, on: boolean, seconds: number): Promise<unknown> {
    return fetch('/api/device/alarm', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ device, on, seconds }),
    }).then((r) => unwrap<unknown>(r))
  },
}

export const eventsApi = {
  list(limit = 100, type?: string): Promise<AlarmEvent[]> {
    const params = new URLSearchParams({ limit: String(limit) })
    if (type) params.set('type', type)
    return fetch(`/api/events?${params.toString()}`, { cache: 'no-store' }).then((r) =>
      unwrap<AlarmEvent[]>(r),
    )
  },

  remove(id: number): Promise<void> {
    return fetch(`/api/events/${id}`, { method: 'DELETE' }).then((r) => unwrap<void>(r))
  },
}

export const settingsApi = {
  get(): Promise<Settings> {
    return fetch('/api/settings', { cache: 'no-store' }).then((r) => unwrap<Settings>(r))
  },

  update(patch: Partial<Settings>): Promise<Settings> {
    return fetch('/api/settings', {
      method: 'PUT',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(patch),
    }).then((r) => unwrap<Settings>(r))
  },
}

export const visionApi = {
  status(device?: string): Promise<VisionStatus> {
    return fetch(withDevice('/api/vision/status', device), { cache: 'no-store' }).then((r) =>
      unwrap<VisionStatus>(r),
    )
  },

  setEnabled(enabled: boolean, device?: string): Promise<VisionStatus> {
    return fetch('/api/vision/enable', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ enabled, device }),
    }).then((r) => unwrap<VisionStatus>(r))
  },
}
