import { http } from './http'
import { qs } from './devices'
import type { TableImportResult, CommTestResult } from './types'
import type { Gateway, GatewayCreate, GatewayCreateOut, GatewaySyncStatus, StaleScan } from './types2'

export const gatewaysApi = {
  list: () => http.get<Gateway[]>('/gateways' + qs({ limit: 500 })),
  create: (d: GatewayCreate) => http.post<GatewayCreateOut>('/gateways', d),
  update: (id: number, d: Partial<GatewayCreate>) => http.patch<Gateway>(`/gateways/${id}`, d),
  remove: (id: number) => http.del(`/gateways/${id}`),
  rotateKey: (id: number) => http.post<{ gateway_code: string; ingest_key: string }>(`/gateways/${id}/rotate-ingest-key`),
  test: (id: number) => http.post<CommTestResult>(`/gateways/${id}/test-connection`, undefined, { timeout: 20000 }),
  importFile: (f: File) => http.upload<TableImportResult>('/gateways/import', f),
  templateUrl: '/gateways/import/template',
}
export const commApi = {
  test: (d: { host: string; port?: number | null; protocol?: string | null; timeout?: number }) =>
    http.post<CommTestResult>('/communication/test', d, { timeout: 20000 }),
  syncStatus: (hours = 24) => http.get<GatewaySyncStatus[]>('/communication/sync-status' + qs({ hours })),
  scanStale: () => http.post<StaleScan>('/communication/scan-stale'),
}
