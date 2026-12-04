import { http } from './http'
import { qs } from './devices'
import type { ActiveModel, ChatResponse, CorePack, Diagnosis, HealthScore, ModelRecoResponse, NativeEngine, Prediction, PyPackage } from './types2'

// AI 推理在 CPU 上可能很慢，超时放宽
const SLOW = { timeout: 180000 }
export interface Reason { code: string; ok: boolean; zh: string; en: string }
export interface SelectedDevice { id: number; device_code: string; name: string; status: string; health_score: number; protocol?: string | null; location?: string | null; model_name?: string | null; analyzer_type?: string | null; components: string[]; active_alarms: number; open_work_orders: number; points_24h: number; score: number; fit: string; missing_components: string[]; reasons: Reason[] }
export interface ModelReco2 { model_name: string; manufacturer?: string | null; analyzer_type?: string | null; units: number; avg_health: number; online_rate: number; score: number; fit: string; missing_components: string[]; reasons: Reason[]; device_codes: string[] }
export interface SelectResult { total_devices: number; considered: number; devices: SelectedDevice[]; models: ModelReco2[]; basis_zh: string; basis_en: string }
export interface Facets { components: string[]; analyzer_types: string[]; protocols: string[]; statuses: string[]; models: string[] }
export interface FeedbackStat { component_name: string; symptom_family?: string | null; total: number; rated: number; unrated: number; correct: number; partially_correct: number; incorrect: number; accuracy?: number | null }

export const aiApi = {
  facets: () => http.get<Facets>('/ai/devices/facets'),
  select: (d: { query?: string | null; components: string[]; analyzer_type?: string | null; protocol?: string | null; online_only: boolean; min_health: number; location?: string | null; limit: number }) =>
    http.post<SelectResult>('/ai/devices/select', d, { timeout: 20000 }),
  feedbackStats: (component_name: string, symptom_family?: string) => http.get<FeedbackStat>('/ai/feedback/stats' + qs({ component_name, symptom_family })),
  feedbackPending: () => http.get<Record<string, any>[]>('/ai/feedback/pending'),
  diagnoses: (q: { device_id?: number; alarm_id?: number; limit?: number } = {}) => http.get<Record<string, any>[]>('/ai/diagnoses' + qs(q)),
  diagnose: (d: { device_id: number; component_name: string; symptom?: string | null; alarm_id?: number | null }) =>
    http.post<Diagnosis>('/ai/diagnose', d, SLOW),
  predict: (d: { device_id: number; component_name: string; horizon_hours: number }) => http.post<Prediction>('/ai/predict', d, SLOW),
  health: (device_id: number) => http.get<HealthScore>(`/ai/health/${device_id}`),
  chat: (d: { message: string; session_id?: number | null; use_rag?: boolean; device_id?: number | null }) =>
    http.post<ChatResponse>('/ai/chat', d, SLOW),
  models: () => http.get<ActiveModel>('/ai/models'),
  setActive: (kind: 'llm' | 'embedding', core_id: string) => http.post<ActiveModel>('/ai/models/active', { kind, core_id }, SLOW),
  unload: (core_id: string) => http.post<ActiveModel>(`/ai/cores/${encodeURIComponent(core_id)}/unload`),
  cores: () => http.get<CorePack[]>('/ai/cores'),
  downloadCore: (id: string) => http.post<CorePack>(`/ai/cores/${encodeURIComponent(id)}/download`, undefined, { timeout: 3600_000 }),
  deleteCore: (id: string) => http.del(`/ai/cores/${encodeURIComponent(id)}`),
  scanLocal: () => http.post('/ai/cores/scan-local'),
  recommend: () => http.get<ModelRecoResponse>('/ai/models/recommend'),
  packages: () => http.get<PyPackage[]>('/ai/packages'),
  installPackage: (id: string) => http.post(`/ai/packages/${encodeURIComponent(id)}/install`, undefined, { timeout: 1800_000 }),
  engines: () => http.get<NativeEngine[]>('/ai/engines'),
  installEngine: (id: string) => http.post<NativeEngine>(`/ai/engines/${encodeURIComponent(id)}/install`, undefined, { timeout: 1800_000 }),
  uninstallEngine: (id: string) => http.del(`/ai/engines/${encodeURIComponent(id)}`),
}
