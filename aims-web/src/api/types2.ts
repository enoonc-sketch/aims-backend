// 第 3 步新增类型（与后端 app/schemas 对应）
export interface Gateway {
  id: number; gateway_code: string; name: string; ip_address?: string | null; port?: number | null
  protocol: string; status: string; last_heartbeat?: string | null; created_at: string
}
export type GatewayCreate = Pick<Gateway, 'gateway_code' | 'name' | 'protocol'> & Partial<Pick<Gateway, 'ip_address' | 'port' | 'status'>>
export interface GatewayCreateOut extends Gateway { ingest_key: string }
export interface GatewaySyncStatus {
  gateway_code: string; gateway_status?: string | null; last_heartbeat?: string | null; hours: number
  batches: number; backfill_batches: number; points_accepted: number; points_backfilled: number
  duplicates_skipped: number; last_ingest_at?: string | null; newest_point_time?: string | null
  lag_seconds?: number | null; oldest_backfilled_point?: string | null
}
export interface StaleScan {
  stale_minutes: number; checked_tags: number; stale_tags: Record<string, unknown>[]; never_reported_tags: number
  comm_alarms_created: number; comm_alarms_suppressed: number; gateways_marked_offline: string[]; devices_marked_offline: string[]
}

export interface Asset {
  id: number; asset_code: string; device_id?: number | null; name: string; category?: string | null
  purchase_date?: string | null; purchase_value?: number | null; depreciation_years: number; status: string
  current_value?: number | null; created_at: string
}
export type AssetCreate = Omit<Asset, 'id' | 'created_at' | 'current_value'>
export interface AssetROI {
  asset_id: number; period_months: number; purchase_value: number; current_value: number
  straight_line_monthly_depreciation: number; accumulated_depreciation: number; net_book_value: number; depreciation_pct: number
}

export interface Alarm {
  id: number; device_id: number; rule_id?: number | null; component_name?: string | null; alarm_type: string
  severity: string; message: string; value?: number | null; status: string
  acknowledged_by?: number | null; acknowledged_at?: string | null; resolved_at?: string | null
  resolved_by?: number | null; resolution?: string | null; triggered_at: string
}
export interface AlarmRule {
  id: number; device_id?: number | null; component_name?: string | null; rule_type: string
  low_limit?: number | null; high_limit?: number | null; severity: string; is_enabled: boolean
  deadband: number; delay_seconds: number; chatter_window_seconds: number; chatter_limit: number
}
export type AlarmRuleCreate = Omit<AlarmRule, 'id' | 'is_enabled' | 'device_id' | 'component_name'> & { device_id: number; component_name: string }
export interface AlarmStats { hourly: { hour: string; count: number }[]; top_components: { device_id?: number | null; component_name?: string | null; count: number }[] }
export interface MaintWindow {
  id: number; device_id: number; device_code?: string | null; component_name?: string | null; kind: string; reason: string
  start_time: string; end_time: string; ended_at?: string | null; status: string; suppressed_breaches: number
  readings_flagged: number; work_order_id?: number | null; created_by?: number | null; created_at?: string | null
}
export interface AlarmShelf { id: number; rule_id?: number | null; component_name?: string | null; reason?: string | null; expires_at?: string | null; created_at?: string | null }
export interface AlarmChain { stages?: Record<string, unknown>; break_points?: string[]; [k: string]: unknown }

export interface MeasurementImportResult {
  import_id: number; file_name: string; device_id: number; row_count: number; rows_inserted: number
  columns_detected: string[]; time_column: string; format: string; status: string; warnings: string[]
}
export interface ImportBatch {
  id: number; file_name: string; device_id?: number | null; device_code?: string | null; row_count: number
  column_count: number; status: string; source: string; external_database_name?: string | null; rows_stored: number; created_at?: string | null
}
export interface HistoryRow {
  time: string; device_id: number; device_code?: string | null; component_name: string; value: number
  quality: string; source: string; import_id?: number | null; source_name?: string | null
}
export interface HistoryPage { total: number; limit: number; offset: number; items: HistoryRow[] }

export interface KnowledgeRef { document_id: number; document_title: string; chunk_id: number; score: number; excerpt: string }
export interface Diagnosis {
  id?: number | null; alarm_id?: number | null; device_id: number; component_name: string; symptom: string
  symptom_auto_detected: boolean; diagnosis: string; confidence: number; recommendation: string
  created_at?: string | null; model_version?: string | null; rule_pack_version?: string | null
  evidence?: Record<string, unknown> | null; references: KnowledgeRef[]
}
export interface Prediction {
  device_id: number; component_name: string; horizon_hours: number; model_name: string; trend?: string | null
  predicted_values: { time: string; value: number; lower?: number | null; upper?: number | null }[]
}
export interface HealthScore { device_id: number; score: number; factors: Record<string, unknown> }
export interface ChatResponse { session_id: number; answer: string; reply?: string | null; sources: string[] }
export interface ActiveModel {
  active_llm?: string | null; active_embedding?: string | null; llm_loaded: boolean; embedding_loaded: boolean
  llm_backend_available: boolean; llm_unavailable_reason?: string | null; embedding_unavailable_reason?: string | null
}
export interface CorePack {
  id: string; name?: string | null; kind?: string | null; license?: string | null; filename?: string | null
  purpose?: string | null; in_db: boolean; size_bytes?: number | null; downloaded_at?: string | null
  engine?: string | null; params?: string | null; quant?: string | null; active: boolean
}
export interface ModelReco {
  id: string; name?: string | null; kind?: string | null; params?: string | null; quant?: string | null; size_bytes: number
  required_ram_gb: number; ram_fit: string; speed_label: string; qualifies: boolean; in_db: boolean; active: boolean; recommended: boolean
}
export interface ModelRecoResponse {
  system: Record<string, unknown>; llm_recommendations: ModelReco[]; embedding_recommendations: ModelReco[]
  recommended_llm_id?: string | null; recommended_embedding_id?: string | null; smallest_llm_id?: string | null
}
export interface PyPackage { id: string; name: string; name_en: string; description: string; description_en: string; installed: boolean; version?: string | null; installable: boolean; bundled: boolean }
export interface NativeEngine { id: string; name: string; name_en: string; description: string; description_en: string; requires: string; installed: boolean; version?: string | null; size_bytes?: number | null; download_size_hint?: number | null; verify_ok?: boolean | null; verify_error?: string | null }
