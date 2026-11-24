from datetime import datetime
from enum import Enum
from typing import Any, Optional

from pydantic import BaseModel, Field

from app.schemas.ai_studio import KnowledgeRef


class DiagnosisRequest(BaseModel):
    device_id: int
    component_name: str
    # Drift / Noise / Response — optional: when omitted (or blank), the symptom is
    # auto-detected from the component's last 24h of measurements (see
    # app/services/symptom_detect.py) so diagnosis works from raw data alone.
    symptom: Optional[str] = None
    # 给某条报警做诊断: 诊断会绑定到该报警, 并刷新它尚未完成的工单
    alarm_id: Optional[int] = None


class DiagnosisResult(BaseModel):
    id: Optional[int] = None
    alarm_id: Optional[int] = None
    device_id: int
    component_name: str
    symptom: str
    symptom_auto_detected: bool = False
    diagnosis: str
    confidence: float
    recommendation: str
    created_at: Optional[datetime] = None
    # 1.0.13 P3：诊断可追溯——本次诊断所用的模型版本与规则包版本快照
    # （取不到时为 "unknown"）；evidence 是诊断依据快照（规则/窗口/点数/知识库/SOP）。
    model_version: Optional[str] = None
    rule_pack_version: Optional[str] = None
    evidence: Optional[dict] = None
    # Knowledge-base excerpts relevant to this fault (empty when the KB has nothing on it)
    references: list[KnowledgeRef] = []


class PredictionRequest(BaseModel):
    device_id: int
    component_name: str
    horizon_hours: int = 24


class PredictionPoint(BaseModel):
    time: datetime
    value: float
    lower: Optional[float] = None  # 95% confidence lower bound
    upper: Optional[float] = None  # 95% confidence upper bound


class PredictionResult(BaseModel):
    device_id: int
    component_name: str
    horizon_hours: int
    model_name: str
    trend: Optional[str] = None  # "rising" | "falling" | "stable"
    predicted_values: list[PredictionPoint]
    # 阶段 C VerifiedForecastingEngine 接入 /ai/predict 后增量下发（旧前端只读
    # predicted_values/model_name/trend，新字段可安全忽略）：
    model_version: Optional[str] = None
    validation_metrics: dict = {}  # 回测 MAE/RMSE/Bias/Coverage_95（全非零时含 MAPE）
    data_quality_status: Optional[str] = None  # GOOD / DEGRADED / REJECTED
    applicable_conditions: Optional[str] = None
    # 数据未过质量门控时的拒绝原因（REJECTED 时 predicted_values 为空，不伪造预测；
    # 样本不足等非冻结拒绝会回退旧 forecast()，此时状态为 DEGRADED 并在此说明原因）
    rejection_reasons: list[str] = []


class HealthScoreResult(BaseModel):
    device_id: int
    score: float
    factors: dict


class ChatRequest(BaseModel):
    session_id: Optional[int] = None
    message: str
    use_rag: bool = False  # retrieve knowledge base context before answering
    # Optional scope: the device picked in AI Center. When set, the live-data context
    # is built around this device (detail, TAGs, recent readings, alarms, work orders,
    # asset) instead of guessing a device from the question text.
    device_id: Optional[int] = None


class ChatResponse(BaseModel):
    session_id: int
    answer: str
    reply: Optional[str] = None  # alias of answer for frontend convenience
    sources: list[str] = []


class CorePackOut(BaseModel):
    """Status of one open-source core/model pack (manifest entry merged with DB row)."""

    id: str  # manifest core id, e.g. ai-diagnosis-rules
    name: Optional[str] = None
    kind: Optional[str] = None
    license: Optional[str] = None
    homepage: Optional[str] = None
    filename: Optional[str] = None
    purpose: Optional[str] = None
    in_db: bool = False
    size_bytes: Optional[int] = None
    downloaded_at: Optional[datetime] = None
    engine: Optional[str] = None
    params: Optional[str] = None
    quant: Optional[str] = None
    active: bool = False
    download_source: Optional[str] = None  # URL that actually delivered the file last time
    download_sources: Optional[list[dict]] = None  # candidate sources [{url, label, kind}]


class DownloadMirrorsUpdate(BaseModel):
    """Mirror policy update — all fields optional; only given fields change."""

    mode: Optional[str] = None  # auto | mirror_first | primary_only
    ghproxy_base: Optional[str] = None
    hf_mirror_base: Optional[str] = None


class CorePackContent(BaseModel):
    id: str
    filename: Optional[str] = None
    kind: Optional[str] = None
    content_json: Optional[Any] = None
    content_text: Optional[str] = None


class ActiveModelRequest(BaseModel):
    kind: str  # "llm" | "embedding"
    core_id: str


class ActiveModelStatus(BaseModel):
    active_llm: Optional[str] = None
    active_embedding: Optional[str] = None
    llm_loaded: bool = False
    embedding_loaded: bool = False
    llm_backend_available: bool = False
    llm_unavailable_reason: Optional[str] = None
    embedding_unavailable_reason: Optional[str] = None


class SystemInfo(BaseModel):
    platform: str
    total_ram_gb: float
    available_ram_gb: float
    cpu_cores: int
    gpu_detected: bool
    gpu_source: Optional[str] = None
    ram_detected: bool  # False means the fallback estimate was used, not a real reading


class ModelRecommendationItem(BaseModel):
    id: str
    name: Optional[str] = None
    kind: Optional[str] = None
    params: Optional[str] = None
    quant: Optional[str] = None
    size_bytes: int = 0
    required_ram_gb: float
    ram_fit: str  # "comfortable" | "tight" | "insufficient" | "unknown"
    speed_label: str  # "fast" | "medium" | "slow"
    qualifies: bool
    in_db: bool
    active: bool
    recommended: bool
    family: Optional[str] = None
    score: float = 0.0  # small-model ranking score (params + Chinese ability), higher = better
    engine_ok: Optional[bool] = None  # False = installed llama-cpp-python too old for this model
    min_llama_cpp: Optional[str] = None
    origin: Optional[str] = None  # "cn" | "overseas"


class ModelRecommendResponse(BaseModel):
    system: SystemInfo
    llm_recommendations: list[ModelRecommendationItem]
    embedding_recommendations: list[ModelRecommendationItem]
    recommended_llm_id: Optional[str] = None
    recommended_embedding_id: Optional[str] = None
    prefer: str = "small"
    small_llm_ids: list[str] = []  # top small models for this machine, best first
    llama_cpp_version: Optional[str] = None


# ---------- Runtime local-AI package installer (AI Center -> Models) ----------
class PyPackageOut(BaseModel):
    id: str
    name: str
    name_en: str
    description: str
    description_en: str
    import_name: str
    installed: bool
    version: Optional[str] = None
    installable: bool = True    # False = 安装版（冻结 EXE）：不能在线安装
    bundled: bool = False       # True = 构建时已内置进安装包


class PyPackageInstallResult(BaseModel):
    package_id: str
    installed: bool
    version: Optional[str] = None
    log_tail: str


# ---------- Standalone native engine installer (AI Center -> Model Download) ----------
# Complements /ai/packages (pip installs, refused inside a frozen EXE): these
# are official prebuilt llama.cpp Windows binaries downloaded from GitHub
# releases into <MODELS_DIR>/engines/ — installable from the packaged EXE.
class NativeEngineOut(BaseModel):
    id: str
    name: str
    name_en: str
    description: str
    description_en: str
    requires: str
    download_size_hint: Optional[int] = None
    installed: bool = False
    tag: Optional[str] = None
    asset: Optional[str] = None
    sha256: Optional[str] = None
    size_bytes: Optional[int] = None
    installed_at: Optional[str] = None
    server_path: Optional[str] = None
    verify_ok: Optional[bool] = None
    verify_error: Optional[str] = None
    version: Optional[str] = None
    download_source: Optional[str] = None  # URL that actually delivered the engine zip


class CoreDeleteResult(BaseModel):
    """模型删除结果（阶段 3-5 补齐：模型生命周期管理，总方案 7.3/7.4）。"""

    id: str
    kind: str  # "llm" | "embedding"
    deleted: bool
    freed_bytes: int = 0
    file_removed: bool = False


class DiagnosisOut(BaseModel):
    """一条已落库的诊断(含依据快照: 知识库摘录 / 建议 SOP / 证据统计 / 校准说明)。"""

    model_config = {"from_attributes": True}
    id: int
    device_id: int
    alarm_id: Optional[int] = None
    component_name: Optional[str] = None
    symptom: Optional[str] = None
    diagnosis: Optional[str] = None
    confidence: Optional[float] = None
    recommendation: Optional[str] = None
    source: Optional[str] = None
    evidence: Optional[dict] = None
    # 1.0.13 P3：版本快照列（字符串，无外键）；1.0.13 之前的旧行为空。
    model_version: Optional[str] = None
    rule_pack_version: Optional[str] = None
    # 阶段 C：人工确认闭环字段（016 迁移）；旧行为空 = 待审核。
    confirm_status: Optional[str] = None
    confirmed_by: Optional[str] = None
    confirmed_cause: Optional[str] = None
    repair_verification_result: Optional[str] = None
    created_at: Optional[datetime] = None


class FeedbackRateIn(BaseModel):
    verdict: str  # correct / partially_correct / incorrect
    actual_root_cause: Optional[str] = None


class FeedbackOut(BaseModel):
    model_config = {"from_attributes": True}
    id: int
    diagnosis_id: int
    work_order_id: Optional[int] = None
    maintenance_record_id: Optional[int] = None
    verdict: str
    outcome: Optional[str] = None
    actual_root_cause: Optional[str] = None
    actual_action: Optional[str] = None
    knowledge_document_id: Optional[int] = None
    created_at: Optional[datetime] = None
    rated_at: Optional[datetime] = None


class FeedbackStats(BaseModel):
    component_name: str
    symptom_family: Optional[str] = None
    total: int
    rated: int
    unrated: int
    correct: int
    partially_correct: int
    incorrect: int
    accuracy: Optional[float] = None


# ---------- 阶段 C：DiagnosisResult 证据契约（任务书 3.4 / 7.4 节） ----------
class EvidenceSourceType(str, Enum):
    """严格区分原始测量事实、统计特征、规则判断、手册知识与 AI 推理。"""

    RAW_MEASUREMENT = "RAW_MEASUREMENT"  # 原始测量数据事实
    STATISTICAL_METRIC = "STATISTICAL_METRIC"  # 统计分析特征（异常模型/统计量）
    RULE_MATCH = "RULE_MATCH"  # 工艺规则判断
    KNOWLEDGE_BASE = "KNOWLEDGE_BASE"  # RAG 检索到的手册片段 / SOP
    AI_INFERENCE = "AI_INFERENCE"  # 大模型/机器学习推理（无依据时必须显式标注）


class DiagnosisEvidenceItem(BaseModel):
    source_type: EvidenceSourceType
    reference_id: str = Field(..., description="测点TAG、规则ID或RAG chunk_id")
    description: str = Field(..., description="具体证据内容摘要")
    observed_value: Optional[str] = None
    timestamp: Optional[datetime] = None


class DiagnosisConfirmStatus(str, Enum):
    PENDING_REVIEW = "PENDING_REVIEW"  # 待人工审核
    CONFIRMED = "CONFIRMED"  # 工程师已确认
    MODIFIED = "MODIFIED"  # 工程师已修正根因
    REJECTED = "REJECTED"  # 误报/已驳回


class DiagnosisResultSchema(BaseModel):
    """任务书 7.4 节统一诊断对象 DiagnosisResult（强制至少包含 1 条可追溯证据）。

    注意与本文件既有的 DiagnosisResult（/ai/diagnose 响应体）区分：那是
    1.0.x 的扁平响应；本契约是阶段 C 的证据链结构，由
    diagnosis_flow.assemble_diagnosis_result 从落库诊断组装。
    """

    diagnosis_id: str
    device_id: int
    device_name: str
    tag: str
    diagnosed_at: datetime
    anomaly_category: str  # 异常类别，如 "气路堵塞"、"检测器漂移"、"传感器冻结"
    severity: str  # LOW / MEDIUM / HIGH / CRITICAL
    probable_causes: list[str]  # 可能原因列表（按概率排序）
    evidences: list[DiagnosisEvidenceItem] = Field(..., min_length=1, description="强制至少包含1条可追溯证据")
    rag_trace_id: Optional[str] = Field(None, description="关联的 RAG 2.0 检索追踪ID")
    related_knowledge_refs: list[str] = Field(default_factory=list)
    recommended_steps: list[str]  # 推荐现场检查与处置步骤
    confidence: float = Field(..., ge=0.0, le=1.0)
    model_version: str
    # 人工闭环与维修验证字段（任务书 3.4 & 7.4 节）
    confirm_status: DiagnosisConfirmStatus = DiagnosisConfirmStatus.PENDING_REVIEW
    confirmed_by: Optional[str] = None
    confirmed_cause: Optional[str] = None
    repair_verification_result: Optional[str] = None


class DiagnosisHumanFeedbackRequest(BaseModel):
    """现场工程师对 AI 诊断结果的确认、修正与拒绝接口载荷。"""

    confirm_status: DiagnosisConfirmStatus
    confirmed_cause: Optional[str] = Field(None, description="当选择 MODIFIED 时填写实际根因")
    repair_verification_result: Optional[str] = Field(None, description="实际维修后设备恢复验证情况")
    comment: Optional[str] = None
