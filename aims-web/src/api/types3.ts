// 第 4 步新增类型
export interface KnowledgeDoc { id: number; title: string; doc_type?: string | null; file_path?: string | null; device_model_id?: number | null; status?: string | null; created_at?: string | null }
export interface KnowledgeChunk { id: number; document_id: number; chunk_index: number; content: string; created_at?: string | null }
export interface KnowledgeHit { chunk_id: number; document_id: number; document_title?: string | null; content: string; score: number }
export interface SourceRef { type: string; title: string; id?: number | null; document_id?: number | null; score?: number | null; excerpt?: string | null }
export interface KnowledgeAsk { answer: string; generated_by: string; grounded: boolean; sources: SourceRef[]; live_context_used: boolean; notes: string[] }

export interface WorkOrder {
  id: number; device_id?: number | null; alarm_id?: number | null; title: string; order_type: string; priority: string; status: string
  assigned_to?: number | null; created_by?: number | null; due_date?: string | null; closed_at?: string | null; created_at: string
  description?: string | null; diagnosis_id?: number | null; sop_id?: number | null
}
export type WorkOrderCreate = Pick<WorkOrder, 'title' | 'order_type' | 'priority' | 'status'> & Partial<Pick<WorkOrder, 'device_id' | 'alarm_id' | 'assigned_to' | 'due_date'>>
export type Outcome = 'fixed' | 'partially_fixed' | 'not_fixed' | 'no_fault_found'
export interface WorkOrderComplete { action_taken: string; outcome: Outcome; root_cause?: string | null; parts_used?: string | null; cost?: number | null; diagnosis_verdict?: 'correct' | 'partially_correct' | 'incorrect' | null }
export interface MaintRecord { id: number; work_order_id?: number | null; device_id?: number | null; action_taken?: string | null; parts_used?: string | null; cost?: number | null; performed_by?: number | null; outcome?: Outcome | null; root_cause?: string | null; performed_at: string }
export interface WorkOrderCompleteOut { work_order: WorkOrder; record: MaintRecord; alarm_id?: number | null; alarm_status?: string | null; feedback_id?: number | null; knowledge_document_id?: number | null }
export interface Sop { id: number; device_model_id?: number | null; sop_type: string; title: string; content: string; version: string; created_at: string }
export interface SopGenerate { device_id: number; device_code: string; sop_type: string; title: string; content: string; lang: string; status: string; generated_by: string; sources: SourceRef[]; notes: string[]; saved_sop_id?: number | null }
export interface SparePart { id: number; part_code: string; name: string; device_model_id?: number | null; stock_qty: number; unit_price?: number | null; supplier?: string | null; updated_at: string }

export interface LabSample { id: number; device_id?: number | null; component_name?: string | null; sample_no?: string | null; lab_value?: number | null; online_value?: number | null; sampled_at?: string | null }
export interface LabCorrelation { id: number; device_id?: number | null; component_name?: string | null; sample_count: number; r_squared?: number | null; slope?: number | null; intercept?: number | null; mean_deviation?: number | null; computed_at?: string | null }
export interface LabPair { sample_id?: number | null; sample_no?: string | null; sampled_at?: string | null; lab: number; online: number; n_points: number; nearest_delta_min: number; diff: number; diff_pct?: number | null }
export interface LabCompare { device_id: number; device_code: string; component_name: string; window_minutes: number; aggregate: string; source: string; sample_count: number; pairs: LabPair[]; unmatched: { sample_no?: string | null; sampled_at?: string | null; reason: string }[]; stats: Record<string, unknown>; calibration_link?: Record<string, unknown> | null }
export interface LabCheck { code: string; ok: boolean; hard: boolean; value: unknown; threshold: unknown; zh: string; en: string }
export interface LabCertify extends LabCompare { status: string; score: number; checks: LabCheck[]; criteria: Record<string, unknown>; disclaimer: Record<string, string>; narrative: string; generated_by: string; notes: string[]; certification_id?: number | null; valid_until?: string | null }
export interface LabCertification { id: number; device_id: number; device_code?: string | null; component_name: string; status: string; score?: number | null; sample_count: number; pair_count: number; r_squared?: number | null; bias_pct?: number | null; mape_pct?: number | null; narrative?: string | null; checks?: LabCheck[] | null; certified_at?: string | null; valid_until?: string | null; expired: boolean }

export interface SeriesStats { component_name: string; count: number; min?: number | null; max?: number | null; mean?: number | null; std?: number | null; sum?: number | null; last?: number | null }
export interface AnalysisCores { device_id: number; hours: number; series: SeriesStats[]; component_sum?: SeriesStats | null; sample_count: number }
export interface MultiTrend { device_id: number; hours: number; series: { component_name: string; points: { time?: string; t?: string; value?: number; v?: number }[] }[] }
export interface Finding { severity: string; code: string; series?: string | null; zh: string; en: string; evidence: Record<string, unknown> }
export interface AnalysisRead { findings: Finding[]; correlations: Record<string, unknown>[]; sum_check?: Record<string, unknown> | null; narrative: string; generated_by: string; notes: string[] }
export interface Dataset { id: number; name: string; source_import_id?: number | null; x_field?: string | null; y_fields?: string[] | null; created_at?: string | null }
export interface Msg { code: string; severity: string; zh: string; en: string }
export interface RoiResult { device_id: number; device_code: string; asset_code?: string | null; metrics: Record<string, unknown>; flags: Msg[]; data_gaps: Msg[]; assumptions: Msg[]; formulas: Msg[]; narrative: string; generated_by: string; notes: string[] }

export interface Template {
  id: number; template_uid: string; name: string; category: string; source: string; description?: string | null; author?: string | null
  tags?: string[] | null; is_public: boolean; is_default: boolean; is_favorite: boolean; scripts_enabled: boolean; current_version: number
  created_at?: string | null; updated_at?: string | null; last_used_at?: string | null
}
export interface TemplateDetail extends Template { content: Record<string, unknown>; versions: number[]; readme?: string | null }
export interface TemplateImportPreview { ok: boolean; filename: string; manifest?: Record<string, any> | null; summary?: Record<string, unknown> | null; conflicts?: Record<string, unknown>[] | null; missing_dependencies?: string[] | null; scripts?: Record<string, unknown> | null; sha256?: string | null; size?: number | null; error?: string | null }

export interface ExtSource { id: number; name: string; base_url: string; login_url: string; username: string; username_selector: string; password_selector: string; submit_selector: string; login_success_selector?: string | null; is_enabled: boolean; status: string; last_login_at?: string | null; last_error?: string | null }
export type ExtSourceCreate = Omit<ExtSource, 'id' | 'status' | 'last_login_at' | 'last_error'> & { password: string }
export interface ExtDatabase {
  id: number; source_id: number; name: string; list_url: string; download_selector: string; data_format: string
  device_code_column?: string | null; component_column?: string | null; time_column?: string | null; value_column?: string | null
  default_device_code?: string | null; default_component_name?: string | null; auto_refresh_enabled: boolean; refresh_interval_minutes?: number | null
  expected_interval_minutes: number; is_enabled: boolean; last_synced_at?: string | null; last_status: string; last_error?: string | null; last_rows_imported: number
}
export interface ExtSyncLog { id: number; database_id: number; triggered_by: string; status: string; file_name?: string | null; rows_downloaded: number; rows_imported: number; gaps_found: number; error_message?: string | null; started_at?: string | null; finished_at?: string | null }
export interface Gap { id: number; database_id?: number | null; device_id: number; component_name: string; gap_start: string; gap_end: string; gap_minutes: number; severity: string; alarm_id?: number | null; resolved: boolean; detected_at?: string | null }

export interface User { id: number; username: string; full_name?: string | null; email?: string | null; is_active: boolean; is_superuser: boolean; last_login_at?: string | null; created_at?: string | null; must_change_password: boolean; roles: string[] }
export interface Role { id: number; code: string; name: string; description?: string | null }
export interface RolePerms extends Role { permissions: string[] }
export interface Permission { code: string; name: string; module?: string | null }
export interface AdvItem { key: string; group: string; label: string; label_en: string; type: string; default: unknown; min?: number | null; max?: number | null; unit?: string; help?: string; restart_required: boolean; stored?: string | null; effective: unknown; is_default: boolean; stored_invalid: boolean; updated_at?: string | null }
export interface AdvSnapshot { groups: { id: string; label: string; label_en: string }[]; items: AdvItem[] }
export interface NetSnapshot { values: Record<string, string>; running: Record<string, string>; pending_restart: string[]; env_file?: string | null; env_error?: string | null; access_urls: string[]; local_addresses: string[]; host_choices: string[] }
export interface SecItem { category: string; name: string; status: 'ok' | 'warn' | 'fail' | string; detail?: string; risk?: string; fix?: string }
export interface SecResult { checked_at: string; score: number; fail: number; warn: number; ok: number; items: SecItem[] }
export interface AuditLog { id: number; user_id?: number | null; action: string; entity?: string | null; entity_id?: string | null; detail?: unknown; ip_address?: string | null; created_at?: string | null }
