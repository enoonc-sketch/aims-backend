import { http, request } from './http'
import { qs } from './devices'
import type { Template, TemplateDetail, TemplateImportPreview } from './types3'

export const tplApi = {
  categories: () => http.get<{ categories: string[] }>('/templates/categories'),
  list: (q: { category?: string; source?: string; q?: string; favorite?: boolean; recent?: boolean } = {}) => http.get<Template[]>('/templates' + qs(q)),
  get: (id: number) => http.get<TemplateDetail>(`/templates/${id}`),
  create: (d: { name: string; category: string; description?: string | null; tags?: string[]; content: Record<string, unknown> }) => http.post<Template>('/templates', d),
  update: (id: number, d: Partial<{ name: string; category: string; description: string | null; tags: string[]; content: Record<string, unknown>; changelog: string }>) => http.put<Template>(`/templates/${id}`, d),
  remove: (id: number) => http.del(`/templates/${id}`),
  duplicate: (id: number) => http.post<Template>(`/templates/${id}/duplicate`),
  favorite: (id: number) => http.post<Template>(`/templates/${id}/favorite`),
  setDefault: (id: number) => http.post<Template>(`/templates/${id}/default`),
  versions: (id: number) => http.get<{ version: number; changelog?: string | null; created_at?: string | null }[] | Record<string, any>>(`/templates/${id}/versions`),
  diff: (id: number, from: number, to: number) => http.get<Record<string, any>>(`/templates/${id}/diff` + qs({ from, to })),
  restore: (id: number, version: number) => http.post<Template>(`/templates/${id}/versions/${version}/restore`),
  apply: (id: number, d: { device_id?: number | null; count?: number | null; start_index?: number | null }) => http.post<{ ok: boolean; result: Record<string, unknown> }>(`/templates/${id}/apply`, d, { timeout: 60000 }),
  usage: (id: number) => http.get<{ id: number; action: string; version: number; target_summary?: string; created_at?: string }[]>(`/templates/${id}/usage`),
  importFiles: (files: File[], confirm: boolean) => {
    const fd = new FormData()
    files.forEach(f => fd.append('files', f))
    return request<{ results: TemplateImportPreview[]; total: number; ok_count: number }>('/templates/import' + qs({ confirm }), { method: 'POST', body: fd, timeout: 120000 })
  },
  logs: () => http.get<Record<string, any>[]>('/templates/import/logs'),
  exportUrl: (id: number) => `/templates/${id}/export`,
  exportBatch: (body: { ids?: number[]; category?: string; all_custom?: boolean }) => request<Response>('/templates/export/batch', { method: 'POST', body, raw: true, timeout: 120000 }),
}
