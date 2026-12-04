import { http } from './http'
import { qs } from './devices'
import type { TableImportResult } from './types'
import type { MaintRecord, Sop, SopGenerate, SparePart, WorkOrder, WorkOrderComplete, WorkOrderCompleteOut, WorkOrderCreate } from './types3'

export const maintApi = {
  orders: (q: { device_id?: number; status?: string; priority?: string } = {}) => http.get<WorkOrder[]>('/maintenance/work-orders' + qs({ limit: 500, ...q })),
  createOrder: (d: WorkOrderCreate & { description?: string | null; diagnosis_id?: number | null }) => http.post<WorkOrder>('/maintenance/work-orders', d),
  updateOrder: (id: number, d: Partial<WorkOrderCreate>) => http.patch<WorkOrder>(`/maintenance/work-orders/${id}`, d),
  closeOrder: (id: number) => http.post<WorkOrder>(`/maintenance/work-orders/${id}/close`),
  completeOrder: (id: number, d: WorkOrderComplete) => http.post<WorkOrderCompleteOut>(`/maintenance/work-orders/${id}/complete`, d, { timeout: 60000 }),
  records: (q: { device_id?: number; work_order_id?: number } = {}) => http.get<MaintRecord[]>('/maintenance/records' + qs({ limit: 200, ...q })),
  sops: (q: { sop_type?: string } = {}) => http.get<Sop[]>('/maintenance/sop' + qs(q)),
  saveSop: (d: Omit<Sop, 'id' | 'created_at'>) => http.post<Sop>('/maintenance/sop', d),
  generateSop: (d: { device_id: number; sop_type: string; component_name?: string | null; lang: string; save: boolean }) =>
    http.post<SopGenerate>('/ai/sop/generate', d, { timeout: 180000 }),
  parts: () => http.get<SparePart[]>('/maintenance/spare-parts' + qs({ limit: 500 })),
  createPart: (d: Omit<SparePart, 'id' | 'updated_at'>) => http.post<SparePart>('/maintenance/spare-parts', d),
  updatePart: (id: number, d: Partial<Pick<SparePart, 'name' | 'stock_qty' | 'unit_price' | 'supplier'>>) => http.patch<SparePart>(`/maintenance/spare-parts/${id}`, d),
  adjustStock: (id: number, delta: number, reason?: string) => http.post<SparePart>(`/maintenance/spare-parts/${id}/adjust-stock`, { delta, reason }),
  importOrders: (f: File) => http.upload<TableImportResult>('/maintenance/work-orders/import', f),
  ordersTemplateUrl: '/maintenance/work-orders/import/template',
}
export const feedbackApi = {
  rate: (diagnosis_id: number, verdict: string, actual_root_cause?: string, work_order_id?: number) =>
    http.post(`/ai/diagnoses/${diagnosis_id}/feedback` + qs({ work_order_id }), { verdict, actual_root_cause }),
}
