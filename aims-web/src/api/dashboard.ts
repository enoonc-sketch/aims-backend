import { http } from './http'
import type { DashboardStats, DeviceHealthPoint } from './types'

export const dashboardApi = {
  stats: () => http.get<DashboardStats>('/dashboard/stats'),
  health: () => http.get<DeviceHealthPoint[]>('/dashboard/health-overview'),
}
