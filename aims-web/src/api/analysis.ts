import { http } from './http'
import type { AnalysisCores, AnalysisRead, Dataset, MultiTrend, RoiResult } from './types3'

export const analysisApi = {
  components: (device_id: number) => http.get<string[]>(`/analysis/components/${device_id}`),
  cores: (device_id: number, components: string[], hours: number, include_sum: boolean) =>
    http.post<AnalysisCores>('/analysis/cores', { device_id, components, hours, include_sum }, { timeout: 60000 }),
  multiTrend: (device_id: number, components: string[], hours: number, max_points = 2000) =>
    http.post<MultiTrend>('/analysis/multi-trend', { device_id, components, hours, max_points }, { timeout: 60000 }),
  read: (d: { device_id?: number | null; components: string[]; hours: number; series?: Record<string, (number | null)[]> | null; check_sum: boolean; lang: string }) =>
    http.post<AnalysisRead>('/ai/analysis/read', d, { timeout: 180000 }),
  datasets: () => http.get<Dataset[]>('/analysis/datasets'),
  removeDataset: (id: number) => http.del(`/analysis/datasets/${id}`),
  importFile: (device_id: number, f: File, name?: string, time_column?: string) => {
    const extra: Record<string, string> = { device_id: String(device_id) }
    if (name) extra.name = name
    if (time_column) extra.time_column = time_column
    return http.upload<Dataset>('/analysis/import', f, extra, { timeout: 300000 })
  },
  templateUrl: '/analysis/import/template',
  roi: (device_id: number, period_months: number, annual_benefit: number | null, lang: string) =>
    http.post<RoiResult>('/ai/roi/generate', { device_id, period_months, annual_benefit, lang }, { timeout: 180000 }),
}
