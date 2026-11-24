/**
 * AI 中心模块的接口类型（阶段 D 第四期）。
 * 与后端 schemas 对齐：app/schemas/device_search.py、app/schemas/ai.py。
 */

export interface DeviceHit {
  id: number;
  device_code: string;
  name: string;
  status: string;
  health_score: number;
  protocol?: string | null;
  location?: string | null;
  ip_address?: string | null;
  model_name?: string | null;
  manufacturer?: string | null;
  analyzer_type?: string | null;
  components: string[];
  gateways: string[];
  asset_code?: string | null;
  active_alarms: number;
  open_work_orders: number;
  points_24h: number;
  lab_samples: number;
  score: number;
  matched_in: string[];
}

export interface ParsedQuery {
  terms: string[];
  components: string[];
  statuses: string[];
  analyzer_types: string[];
  protocols: string[];
}

export interface DeviceSearchResponse {
  query: string;
  parsed: ParsedQuery;
  total: number;
  items: DeviceHit[];
}

export interface DeviceLink {
  menu: string;
  label_zh: string;
  label_en: string;
  count?: number | null;
  detail?: string | null;
}

export interface DeviceContext {
  device: DeviceHit;
  links: DeviceLink[];
}

export interface DeviceFacets {
  components: string[];
  analyzer_types: string[];
  protocols: string[];
  statuses: string[];
  models: string[];
}

export interface ReasonOut {
  code: string;
  ok: boolean;
  zh: string;
  en: string;
}

export interface SelectedDevice extends DeviceHit {
  fit: string;
  missing_components: string[];
  reasons: ReasonOut[];
}

export interface ModelRecommendation {
  model_name: string;
  manufacturer?: string | null;
  analyzer_type?: string | null;
  units: number;
  avg_health: number;
  online_rate: number;
  avg_active_alarms: number;
  avg_open_work_orders: number;
  protocols: string[];
  components: string[];
  device_codes: string[];
  score: number;
  fit: string;
  missing_components: string[];
  reasons: ReasonOut[];
}

export interface DeviceSelectResponse {
  requirement: {
    components: string[];
    analyzer_types: string[];
    protocols: string[];
    online_only: boolean;
    min_health: number;
    location?: string | null;
    keywords: string[];
  };
  total_devices: number;
  considered: number;
  devices: SelectedDevice[];
  models: ModelRecommendation[];
  basis_zh: string;
  basis_en: string;
}

export interface KnowledgeRef {
  document_id: number;
  document_title: string;
  chunk_id: number;
  score: number;
  excerpt: string;
}

export interface DiagnosisResult {
  id?: number | null;
  alarm_id?: number | null;
  device_id: number;
  component_name: string;
  symptom: string;
  symptom_auto_detected: boolean;
  diagnosis: string;
  confidence: number;
  recommendation: string;
  created_at?: string | null;
  model_version?: string | null;
  rule_pack_version?: string | null;
  evidence?: Record<string, unknown> | null;
  references: KnowledgeRef[];
}

export type EvidenceSourceType =
  | 'RAW_MEASUREMENT'
  | 'STATISTICAL_METRIC'
  | 'RULE_MATCH'
  | 'KNOWLEDGE_BASE'
  | 'AI_INFERENCE';

export interface DiagnosisEvidenceItem {
  source_type: EvidenceSourceType;
  reference_id: string;
  description: string;
  observed_value?: string | null;
  timestamp?: string | null;
}

export type DiagnosisConfirmStatus = 'PENDING_REVIEW' | 'CONFIRMED' | 'MODIFIED' | 'REJECTED';

export interface DiagnosisResultSchema {
  diagnosis_id: string;
  device_id: number;
  device_name: string;
  tag: string;
  diagnosed_at: string;
  anomaly_category: string;
  severity: string;
  probable_causes: string[];
  evidences: DiagnosisEvidenceItem[];
  rag_trace_id?: string | null;
  related_knowledge_refs: string[];
  recommended_steps: string[];
  confidence: number;
  model_version: string;
  confirm_status: DiagnosisConfirmStatus;
  confirmed_by?: string | null;
  confirmed_cause?: string | null;
  repair_verification_result?: string | null;
}

export interface PredictionPoint {
  time: string;
  value: number;
  lower?: number | null;
  upper?: number | null;
}

export interface PredictionResult {
  device_id: number;
  component_name: string;
  horizon_hours: number;
  model_name: string;
  trend?: string | null;
  predicted_values: PredictionPoint[];
}

export interface HealthScoreResult {
  device_id: number;
  score: number;
  factors: Record<string, unknown>;
}

export interface ChatResponse {
  session_id: number;
  answer: string;
  reply?: string | null;
  sources: string[];
}

export interface CorePackOut {
  id: string;
  name?: string | null;
  kind?: string | null;
  license?: string | null;
  homepage?: string | null;
  filename?: string | null;
  purpose?: string | null;
  in_db: boolean;
  size_bytes?: number | null;
  downloaded_at?: string | null;
  engine?: string | null;
  params?: string | null;
  quant?: string | null;
  active: boolean;
  download_source?: string | null;
  download_sources?: Array<{ url: string; label: string; kind: string }> | null;
}

export interface DownloadMirrorMode {
  id: string;
  label: string;
}

export interface DownloadMirrorsOut {
  mode: string;
  modes: DownloadMirrorMode[];
  hf_mirror_base: string;
  ghproxy_base: string;
  rules: Array<{ host: string; mirror: string; label: string }>;
}

export interface PyPackageOut {
  id: string;
  name: string;
  name_en: string;
  description: string;
  description_en: string;
  import_name: string;
  installed: boolean;
  version?: string | null;
  installable: boolean;
  bundled: boolean;
}

export interface NativeEngineOut {
  id: string;
  name: string;
  name_en: string;
  description: string;
  description_en: string;
  requires: string;
  download_size_hint?: number | null;
  installed: boolean;
  tag?: string | null;
  asset?: string | null;
  sha256?: string | null;
  size_bytes?: number | null;
  installed_at?: string | null;
  server_path?: string | null;
  verify_ok?: boolean | null;
  verify_error?: string | null;
  version?: string | null;
  download_source?: string | null;
}

export interface ModelRecommendationItem {
  id: string;
  name?: string | null;
  kind?: string | null;
  params?: string | null;
  quant?: string | null;
  size_bytes: number;
  required_ram_gb: number;
  ram_fit: string;
  speed_label: string;
  qualifies: boolean;
  in_db: boolean;
  active: boolean;
  recommended: boolean;
  family?: string | null;
  score: number;
  engine_ok?: boolean | null;
  min_llama_cpp?: string | null;
  origin?: string | null;
}

export interface ModelRecommendResponse {
  system: {
    platform: string;
    total_ram_gb: number;
    available_ram_gb: number;
    cpu_cores: number;
    gpu_detected: boolean;
    gpu_source?: string | null;
    ram_detected: boolean;
  };
  llm_recommendations: ModelRecommendationItem[];
  embedding_recommendations: ModelRecommendationItem[];
  recommended_llm_id?: string | null;
  recommended_embedding_id?: string | null;
  prefer: string;
  small_llm_ids: string[];
  llama_cpp_version?: string | null;
}

/** 置信度归一化为百分比（与旧页面 aiPct 口径一致：≤1 按小数，否则按百分数）。 */
export function pct(c: number | null | undefined): number {
  const v = Number(c) || 0;
  return Math.round(v <= 1 ? v * 100 : v);
}

export function statusTagClass(status: string): string {
  // 旧 aiStatusTag：online=绿 offline=灰 warning=黄 其余=红
  return status === 'online' ? 'tag-g' : status === 'offline' ? 'tag-o' : status === 'warning' ? 'tag-w' : 'tag-r';
}

export function fmtBytes(n: number | null | undefined): string {
  if (!n) return '?';
  if (n > 1e9) return `${(n / 1e9).toFixed(2)} GB`;
  if (n > 1e6) return `${(n / 1e6).toFixed(1)} MB`;
  if (n > 1e3) return `${(n / 1e3).toFixed(1)} KB`;
  return `${n} B`;
}
