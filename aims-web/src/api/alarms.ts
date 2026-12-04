import { http } from './http'
import { qs } from './devices'
import type { Alarm, AlarmRule, AlarmRuleCreate, AlarmStats, MaintWindow, AlarmShelf, AlarmChain } from './types2'

export const alarmsApi = {
  list: (q: { device_id?: number; status?: string; severity?: string; skip?: number; limit?: number } = {}) =>
    http.get<Alarm[]>('/alarms' + qs({ limit: 200, ...q })),
  ack: (id: number) => http.post<Alarm>(`/alarms/${id}/acknowledge`, {}),
  resolve: (id: number, resolution?: string) => http.post<Alarm>(`/alarms/${id}/resolve`, { resolution }),
  stats: (limit = 10) => http.get<AlarmStats>('/alarms/stats' + qs({ limit })),
  rules: () => http.get<AlarmRule[]>('/alarms/rules'),
  createRule: (d: AlarmRuleCreate) => http.post<AlarmRule>('/alarms/rules', d),
  diagnose: (id: number) => http.post(`/alarms/${id}/diagnose`, undefined, { timeout: 120000 }),
  chain: (id: number) => http.get<AlarmChain>(`/alarms/${id}/chain`),
  shelves: () => http.get<AlarmShelf[]>('/alarms/shelves'),
  createShelf: (d: Omit<AlarmShelf, 'id' | 'created_at'>) => http.post<AlarmShelf>('/alarms/shelves', d),
  removeShelf: (id: number) => http.del(`/alarms/shelves/${id}`),
}
// 与旧版一致使用 /maintenance/windows（WindowCreate：device_id 必填、reason 至少 2 个字、end_time 与 duration_minutes 二选一）
export const windowsApi = {
  list: (include_ended = true, device_id?: number) => http.get<MaintWindow[]>('/maintenance/windows' + qs({ include_ended, device_id, limit: 200 })),
  create: (d: { device_id: number; component_name?: string | null; kind?: string; reason: string; start_time?: string | null; end_time?: string | null; duration_minutes?: number | null; work_order_id?: number | null }) =>
    http.post<MaintWindow>('/maintenance/windows', d),
  end: (id: number) => http.post<MaintWindow>(`/maintenance/windows/${id}/end`),
}
