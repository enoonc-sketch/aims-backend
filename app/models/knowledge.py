"""Knowledge base domain models (3 tables).

Uses pgvector Vector type when running on PostgreSQL and pgvector is installed.
Falls back to JSON storage of the embedding list otherwise (SQLite / EXE).

Stage B (RAG 2.0): KnowledgeChunk carries structured industrial metadata
(device family/model, component, alarm code, fault/symptom/cause/solution,
document provenance, authority weight, active flag) so hybrid retrieval can
pre-filter and rerank on exact fields instead of relying on text similarity
alone. RagRetrievalTrace persists one row per search for explainability.
"""
from sqlalchemy import Column, DateTime, Float, ForeignKey, Index, Integer, String, Text, JSON, func

from app.core.config import settings
from app.db.base import Base

def _embedding_type():
    """pgvector `vector(N)` when available, JSON otherwise.

    EMBEDDING_STORAGE lets an installation opt out explicitly: the Windows offline
    build ships PostgreSQL binaries and compiles pgvector next to them, but if that
    extension cannot be built on a given build machine the installer sets
    EMBEDDING_STORAGE=json so a PostgreSQL install still starts — knowledge-base
    retrieval then uses the same application-side cosine path as SQLite, instead of
    failing at CREATE TABLE time with "type vector does not exist".
    """
    if settings.is_sqlite:
        return JSON
    mode = (getattr(settings, "EMBEDDING_STORAGE", "auto") or "auto").strip().lower()
    if mode == "json":
        return JSON
    try:
        from pgvector.sqlalchemy import Vector

        return Vector(settings.AI_EMBEDDING_DIM)
    except Exception:
        if mode == "vector":
            raise
        return JSON


EmbeddingType = _embedding_type()


class KnowledgeDocument(Base):
    __tablename__ = "knowledge_documents"

    id = Column(Integer, primary_key=True)
    title = Column(String(255), nullable=False)
    doc_type = Column(String(30))
    file_path = Column(String(500))
    device_model_id = Column(Integer, ForeignKey("device_models.id"))
    uploaded_by = Column(Integer, ForeignKey("users.id"))
    status = Column(String(20), default="processing")
    created_at = Column(DateTime(timezone=True), server_default=func.now())


class KnowledgeChunk(Base):
    __tablename__ = "knowledge_chunks"
    __table_args__ = (
        Index("idx_kchunk_meta", "device_model", "alarm_code", "component"),
        Index("idx_kchunk_active", "is_active"),
    )

    id = Column(Integer, primary_key=True)
    document_id = Column(Integer, ForeignKey("knowledge_documents.id", ondelete="CASCADE"), nullable=False)
    chunk_index = Column(Integer, nullable=False, default=0)
    content = Column(Text, nullable=False)
    embedding = Column(EmbeddingType)  # Vector on Postgres, JSON otherwise
    # --- Stage B (RAG 2.0) structured industrial metadata (all optional) ---
    device_family = Column(String(64), index=True)      # 设备系列，如 "GC", "CEMS"
    device_model = Column(String(64), index=True)       # 具体型号，如 "GC-2000"
    component = Column(String(64), index=True)          # 关键部件，如 "FID检测器", "采样泵"
    alarm_code = Column(String(64), index=True)         # 报警/故障代码，如 "ERR_104"
    fault_type = Column(String(64))                     # 故障类别
    symptom = Column(Text)                              # 故障现象
    cause = Column(Text)                                # 根因分析
    solution = Column(Text)                             # 处置与维修步骤
    document_source = Column(String(128))               # 文档来源，如 "原厂维修手册"
    document_version = Column(String(32), default="1.0", server_default="1.0")
    applicable_condition = Column(String(256))          # 适用工况条件
    authority_weight = Column(Float, nullable=False, default=1.0, server_default="1.0")
    is_active = Column(Integer, nullable=False, default=1, server_default="1")
    created_at = Column(DateTime(timezone=True), server_default=func.now())


class RagRetrievalTrace(Base):
    """One row per hybrid search: per-channel candidates/ranks, RRF fusion
    result, reranked finals and latency — so every AI answer can be traced
    back to the exact chunks and scores that produced it."""
    __tablename__ = "rag_retrieval_traces"
    __table_args__ = (
        Index("idx_ragtrace_created", "created_at"),
        Index("idx_ragtrace_device", "device_id"),
    )

    id = Column(Integer, primary_key=True)
    trace_id = Column(String(64), unique=True, nullable=False, index=True)
    user_id = Column(Integer)
    device_id = Column(Integer)
    query_text = Column(Text, nullable=False, default="")
    filter_conditions = Column(JSON)
    vector_candidates = Column(JSON, nullable=False, default=list)
    lexical_candidates = Column(JSON, nullable=False, default=list)
    rrf_candidates = Column(JSON, nullable=False, default=list)
    reranked_results = Column(JSON, nullable=False, default=list)
    latency_ms = Column(Integer, nullable=False, default=0)
    created_at = Column(DateTime(timezone=True), server_default=func.now())
