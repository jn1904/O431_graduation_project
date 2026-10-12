import type { Task } from './types'

const BASE = '/api/tasks'

async function unwrap<T>(res: Response): Promise<T> {
  if (!res.ok) {
    let message = `HTTP ${res.status} ${res.statusText}`
    try {
      const body = (await res.json()) as { error?: string }
      if (body && typeof body.error === 'string') {
        message = body.error
      }
    } catch {
      /* not a JSON error body, keep the HTTP message */
    }
    throw new Error(message)
  }
  if (res.status === 204) {
    return undefined as T
  }
  return (await res.json()) as T
}

export const api = {
  list(done?: boolean): Promise<Task[]> {
    const query = done === undefined ? '' : `?done=${done}`
    return fetch(`${BASE}${query}`).then((r) => unwrap<Task[]>(r))
  },

  get(id: number): Promise<Task> {
    return fetch(`${BASE}/${id}`).then((r) => unwrap<Task>(r))
  },

  create(title: string, description: string): Promise<Task> {
    return fetch(BASE, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ title, description }),
    }).then((r) => unwrap<Task>(r))
  },

  update(task: Task): Promise<Task> {
    return fetch(`${BASE}/${task.id}`, {
      method: 'PUT',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({
        title: task.title,
        description: task.description,
        done: task.done,
      }),
    }).then((r) => unwrap<Task>(r))
  },

  remove(id: number): Promise<void> {
    return fetch(`${BASE}/${id}`, { method: 'DELETE' }).then((r) => unwrap<void>(r))
  },
}

import type { CameraStatus, Recording } from './types'

async function unwrapBlob(res: Response): Promise<Blob | null> {
  if (res.status === 204) {
    return null
  }
  if (!res.ok) {
    throw new Error(`HTTP ${res.status} ${res.statusText}`)
  }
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
    return fetch('/api/recordings/stop', { method: 'POST' }).then((r) =>
      unwrap<Recording>(r),
    )
  },

  listRecordings(): Promise<Recording[]> {
    return fetch('/api/recordings', { cache: 'no-store' }).then((r) =>
      unwrap<Recording[]>(r),
    )
  },

  removeRecording(id: number): Promise<void> {
    return fetch(`/api/recordings/${id}`, { method: 'DELETE' }).then((r) =>
      unwrap<void>(r),
    )
  },
}
