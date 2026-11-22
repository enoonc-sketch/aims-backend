import { http } from './http'
import { qs } from './devices'
import type { TableImportResult } from './types'
import type { LabCertification, LabCertify, LabCompare, LabCorrelation, LabSample } from './types3'

export interface CompareReq { device_id: number; component_name: string; window_minutes: number; aggregate: 'mean' | 'median' | 'nearest'; date_from?: string | null; date_to?: string | null }
export const labApi = {
  samples: (q: { device_id?: number; component_name?: string } = {}) => http.get<LabSample[]>('/lab/samples' + qs({ limit: 500, ...q })),
  createSample: (d: Omit<LabSample, 'id'>) => http.post<LabSample>('/lab/samples', d),
  removeSample: (id: number) => http.del(`/lab/samples/${id}`),
  importFile: (f: File) => http.upload<TableImportResult>('/lab/samples/import', f),
  templateUrl: '/lab/samples/import/template',
  correlations: (device_id?: number) => http.get<LabCorrelation[]>('/lab/correlations' + qs({ device_id })),
  compute: (device_id: number, component_name: string) => http.post<LabCorrelation>('/lab/correlations/compute', { device_id, component_name }),
  compare: (d: CompareReq) => http.post<LabCompare>('/lab/analysis-compare', d, { timeout: 60000 }),
  certify: (d: CompareReq & { lang: string; persist: boolean; valid_days?: number }) => http.post<LabCertify>('/lab/certify', d, { timeout: 180000 }),
  dataCoverage: (device_id: number, component_name: string, window_minutes = 30) =>
    http.get<Record<string, any>>('/lab/data-coverage' + qs({ device_id, component_name, window_minutes })),
  certifications: (q: { device_id?: number; component_name?: string; latest?: boolean } = {}) => http.get<LabCertification[]>('/lab/certifications' + qs(q)),
}
