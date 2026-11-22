export type DeviceStatus = 'online' | 'offline' | 'warning' | 'fault' | 'calibrating' | 'maintenance' | string

export interface DeviceComponent {
  id: number
  component_name: string
  unit: string
  is_major: boolean
  low_limit?: number | null
  high_limit?: number | null
  gateway_id?: number | null
  tag_address?: string | null
}
export interface Device {
  id: number
  device_code: string
  name: string
  model_id?: number | null
  protocol: string
  location?: string | null
  status: DeviceStatus
  health_score: number
  ip_address?: string | null
  installed_at?: string | null
  created_at: string
  updated_at: string
  components: DeviceComponent[]
}
export type DeviceCreate = Pick<Device, 'device_code' | 'name' | 'protocol'> &
  Partial<Pick<Device, 'model_id' | 'location' | 'status' | 'health_score' | 'ip_address' | 'installed_at'>>
export type DeviceUpdate = Partial<Pick<Device, 'name' | 'protocol' | 'location' | 'status' | 'health_score' | 'ip_address'>>

export interface DashboardStats {
  total_devices: number
  online_devices: number
  warning_devices: number
  fault_devices: number
  alarms_today: number
  open_work_orders: number
}
export interface DeviceHealthPoint { device_code: string; health_score: number; status: DeviceStatus }

export interface TableImportResult {
  file_name: string
  row_count: number
  columns_detected: Record<string, string>
  inserted: number
  updated: number
  skipped: number
  status: 'done' | 'failed' | string
  warnings: string[]
}
export interface CommTestResult { success: boolean; latency_ms?: number | null; message: string; detail?: string | null }

export interface TrendPoint { time: string; value: number }
export interface TrendSeries { component_name: string; points: TrendPoint[] }

export interface CalibrationRecord {
  id: number
  device_id: number
  component_name?: string | null
  calibrated_at?: string | null
  calibration_gas?: string | null
  result?: string | null
  deviation?: number | null
  operator?: string | null
  notes?: string | null
  gas_batch?: string | null
  gas_concentration?: number | null
  gas_expires_at?: string | null
  deviation_before?: number | null
  deviation_after?: number | null
}
export type CalibrationCreate = Omit<CalibrationRecord, 'id'> & { next_due?: string | null }
export interface CalibrationDue {
  device_id: number
  device_code: string
  device_name?: string | null
  next_due: string
  days_left: number
  overdue: boolean
}
export interface CalibrationTrend {
  device_id: number
  device_code: string
  component_name?: string | null
  n: number
  points: { calibration_id: number; calibrated_at?: string | null; deviation?: number | null; result?: string | null }[]
  slope_per_day?: number | null
  first_last_diff: number
  direction: 'increasing' | 'decreasing' | 'stable' | string
}
