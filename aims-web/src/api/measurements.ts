import { http } from './http'
import { qs } from './devices'
import type { TrendSeries } from './types'
import type { HistoryPage, ImportBatch, MeasurementImportResult } from './types2'

export const measurementsApi = {
  trend: (device_id: number, components: string[], hours = 24, limit = 5000) =>
    http.get<TrendSeries[]>('/measurements/trend' + qs({ device_id, components, hours, limit })),
  components: (device_id: number, source?: 'local' | 'cloud') => http.get<string[]>('/measurements/components' + qs({ device_id, source })),
  history: (q: { device_id?: number; component_name?: string; source?: string; import_id?: number; start?: string; end?: string; limit?: number; offset?: number }) =>
    http.get<HistoryPage>('/measurements/history' + qs(q)),
  imports: (source?: 'local' | 'cloud', limit = 100) => http.get<ImportBatch[]>('/measurements/imports' + qs({ source, limit })),
  removeImport: (id: number) => http.del(`/measurements/imports/${id}`),
  importFile: (device_id: number, f: File, time_column?: string) => {
    const extra: Record<string, string> = { device_id: String(device_id) }
    if (time_column) extra.time_column = time_column
    return http.upload<MeasurementImportResult>('/measurements/import', f, extra, { timeout: 300000 })
  },
}
