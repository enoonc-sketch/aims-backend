import { http } from './http'
import type { Device, DeviceCreate, DeviceUpdate, DeviceComponent, TableImportResult, CommTestResult } from './types'

const qs = (o: Record<string, unknown>) => {
  const p = new URLSearchParams()
  Object.entries(o).forEach(([k, v]) => {
    if (v === undefined || v === null || v === '') return
    ;(Array.isArray(v) ? v : [v]).forEach(x => p.append(k, String(x)))
  })
  const s = p.toString()
  return s ? '?' + s : ''
}
export { qs }

export const devicesApi = {
  list: (q: { q?: string; status?: string; skip?: number; limit?: number } = {}) =>
    http.get<Device[]>('/devices' + qs({ limit: 500, ...q })),
  get: (id: number) => http.get<Device>(`/devices/${id}`),
  create: (d: DeviceCreate) => http.post<Device>('/devices', d),
  update: (id: number, d: DeviceUpdate) => http.patch<Device>(`/devices/${id}`, d),
  remove: (id: number) => http.del(`/devices/${id}`),
  components: (id: number) => http.get<DeviceComponent[]>(`/devices/${id}/components`),
  testConnection: (id: number, port?: number) =>
    http.post<CommTestResult>(`/devices/${id}/test-connection` + qs({ port }), undefined, { timeout: 20000 }),
  importFile: (f: File) => http.upload<TableImportResult>('/devices/import', f),
  importTags: (f: File) => http.upload<TableImportResult>('/devices/tags/import', f),
  templateUrl: '/devices/import/template',
  tagTemplateUrl: '/devices/tags/import/template',
}
