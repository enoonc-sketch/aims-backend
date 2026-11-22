import { http } from './http'
import { qs } from './devices'
import type { TableImportResult } from './types'
import type { Asset, AssetCreate, AssetROI } from './types2'

export const assetsApi = {
  list: (q: { q?: string; status?: string; device_id?: number } = {}) => http.get<Asset[]>('/assets' + qs({ limit: 500, ...q })),
  create: (d: AssetCreate) => http.post<Asset>('/assets', d),
  update: (id: number, d: Partial<Pick<Asset, 'name' | 'category' | 'status' | 'current_value'>>) => http.patch<Asset>(`/assets/${id}`, d),
  remove: (id: number) => http.del(`/assets/${id}`),
  roi: (id: number, period_months = 12, persist = false) => http.get<AssetROI>(`/assets/${id}/roi` + qs({ period_months, persist })),
  importFile: (f: File) => http.upload<TableImportResult>('/assets/import', f),
  templateUrl: '/assets/import/template',
}
