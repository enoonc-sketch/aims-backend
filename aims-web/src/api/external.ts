import { http } from './http'
import { qs } from './devices'
import type { ExtDatabase, ExtSource, ExtSourceCreate, ExtSyncLog, Gap } from './types3'

export const extApi = {
  sources: () => http.get<ExtSource[]>('/external/sources'),
  createSource: (d: ExtSourceCreate) => http.post<ExtSource>('/external/sources', d),
  updateSource: (id: number, d: Partial<ExtSourceCreate>) => http.put<ExtSource>(`/external/sources/${id}`, d),
  removeSource: (id: number) => http.del(`/external/sources/${id}`),
  testLogin: (id: number) => http.post<Record<string, any>>(`/external/sources/${id}/test-login`, undefined, { timeout: 120000 }),
  databases: () => http.get<ExtDatabase[]>('/external/databases'),
  createDatabase: (d: Partial<ExtDatabase>) => http.post<ExtDatabase>('/external/databases', d),
  updateDatabase: (id: number, d: Partial<ExtDatabase>) => http.put<ExtDatabase>(`/external/databases/${id}`, d),
  removeDatabase: (id: number) => http.del(`/external/databases/${id}`),
  refresh: (id: number) => http.post<{ rows_downloaded: number; rows_imported: number; gaps_found: number; status: string; error_message?: string | null }>(`/external/databases/${id}/refresh`, undefined, { timeout: 600000 }),
  logs: (id: number) => http.get<ExtSyncLog[]>(`/external/databases/${id}/logs`),
  health: (id: number) => http.get<Record<string, any>>(`/external/databases/${id}/health`),
  gaps: (q: { device_id?: number; resolved?: boolean } = {}) => http.get<Gap[]>('/external/gaps' + qs({ limit: 500, ...q })),
  resolveGap: (id: number) => http.post<Gap>(`/external/gaps/${id}/resolve`),
  coverage: (device_id: number, component_name: string, hours = 168, expected_interval_minutes = 60) =>
    http.get<Record<string, any>>('/external/coverage' + qs({ device_id, component_name, hours, expected_interval_minutes })),
}
