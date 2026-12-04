import { http } from './http'
import { qs } from './devices'
import type { CalibrationRecord, CalibrationCreate, CalibrationDue, CalibrationTrend } from './types'

export const calibrationApi = {
  list: (q: { device_id?: number; component_name?: string; result?: string; skip?: number; limit?: number } = {}) =>
    http.get<CalibrationRecord[]>('/calibration/' + qs({ limit: 200, ...q })),
  create: (d: CalibrationCreate) => http.post<CalibrationRecord>('/calibration/', d),
  update: (id: number, d: Partial<CalibrationCreate>) => http.patch<CalibrationRecord>(`/calibration/${id}`, d),
  remove: (id: number) => http.del(`/calibration/${id}`),
  due: (days = 7) => http.get<CalibrationDue[]>('/calibration/due' + qs({ days })),
  trend: (device_id: number, component_name?: string) =>
    http.get<CalibrationTrend>(`/calibration/${device_id}/trend` + qs({ component_name })),
}
