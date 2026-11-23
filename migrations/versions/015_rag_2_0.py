"""RAG 2.0 混合检索：knowledge_chunks 结构化元数据 + 检索追踪表。

Revision ID: 015_rag_2_0
Revises: 014_maint_windows_ingest_log

- knowledge_chunks 新增结构化工业元数据列（device_family/device_model/
  component/alarm_code/fault_type/symptom/cause/solution/document_source/
  document_version/applicable_condition/authority_weight/is_active），
  供混合检索做元数据精确匹配与领域重排序。
- 新建 rag_retrieval_traces 表，持久化每次检索的各路候选、RRF 融合与
  重排序结果（可解释性追踪）。
- 回填：从 knowledge_documents.device_model_id 关联 device_models.model_name
  把型号名回填到 chunk.device_model（幂等，只填 NULL）。
- PostgreSQL 额外：pg_trgm 扩展 + content 的 GIN trigram 索引（词项通道）。

与 007/009/010/014 相同：001_initial 按当前模型 create_all，全新库已包含
这些结构；迁移必须幂等（逐列/逐表/逐索引守卫）。
"""
from alembic import op
import sqlalchemy as sa

revision = "015_rag_2_0"
down_revision = "014_maint_windows_ingest_log"
branch_labels = None
depends_on = None


def _has_table(name):
    return sa.inspect(op.get_bind()).has_table(name)


def _columns(table):
    insp = sa.inspect(op.get_bind())
    if not insp.has_table(table):
        return set()
    return {c["name"] for c in insp.get_columns(table)}


def _has_index(table, name):
    insp = sa.inspect(op.get_bind())
    return insp.has_table(table) and any(i["name"] == name for i in insp.get_indexes(table))


_CHUNK_COLUMNS = [
    ("device_family", sa.Column("device_family", sa.String(64))),
    ("device_model", sa.Column("device_model", sa.String(64))),
    ("component", sa.Column("component", sa.String(64))),
    ("alarm_code", sa.Column("alarm_code", sa.String(64))),
    ("fault_type", sa.Column("fault_type", sa.String(64))),
    ("symptom", sa.Column("symptom", sa.Text())),
    ("cause", sa.Column("cause", sa.Text())),
    ("solution", sa.Column("solution", sa.Text())),
    ("document_source", sa.Column("document_source", sa.String(128))),
    ("document_version", sa.Column("document_version", sa.String(32), server_default="1.0")),
    ("applicable_condition", sa.Column("applicable_condition", sa.String(256))),
    ("authority_weight", sa.Column("authority_weight", sa.Float(), nullable=False, server_default="1.0")),
    ("is_active", sa.Column("is_active", sa.Integer(), nullable=False, server_default="1")),
]


def upgrade():
    existing = _columns("knowledge_chunks")
    if existing:  # 表不存在时（极端旧库）跳过加列，create_all 路径会建全表
        for name, col in _CHUNK_COLUMNS:
            if name not in existing:
                op.add_column("knowledge_chunks", col)

    if not _has_table("rag_retrieval_traces"):
        op.create_table(
            "rag_retrieval_traces",
            sa.Column("id", sa.Integer(), primary_key=True),
            sa.Column("trace_id", sa.String(64), nullable=False, unique=True),
            sa.Column("user_id", sa.Integer()),
            sa.Column("device_id", sa.Integer()),
            sa.Column("query_text", sa.Text(), nullable=False, server_default=""),
            sa.Column("filter_conditions", sa.JSON()),
            sa.Column("vector_candidates", sa.JSON(), nullable=False, server_default="[]"),
            sa.Column("lexical_candidates", sa.JSON(), nullable=False, server_default="[]"),
            sa.Column("rrf_candidates", sa.JSON(), nullable=False, server_default="[]"),
            sa.Column("reranked_results", sa.JSON(), nullable=False, server_default="[]"),
            sa.Column("latency_ms", sa.Integer(), nullable=False, server_default="0"),
            sa.Column("created_at", sa.DateTime(timezone=True), server_default=sa.func.now()),
        )
    if not _has_index("rag_retrieval_traces", "idx_ragtrace_created"):
        op.create_index("idx_ragtrace_created", "rag_retrieval_traces", ["created_at"])
    if not _has_index("rag_retrieval_traces", "idx_ragtrace_device"):
        op.create_index("idx_ragtrace_device", "rag_retrieval_traces", ["device_id"])

    if _has_table("knowledge_chunks"):
        if not _has_index("knowledge_chunks", "idx_kchunk_meta"):
            op.create_index("idx_kchunk_meta", "knowledge_chunks",
                            ["device_model", "alarm_code", "component"])
        if not _has_index("knowledge_chunks", "idx_kchunk_active"):
            op.create_index("idx_kchunk_active", "knowledge_chunks", ["is_active"])
        # 回填型号名（幂等：只填 device_model 为 NULL 且文档挂了型号的 chunk）
        if _has_table("knowledge_documents") and _has_table("device_models"):
            op.execute(
                """
                UPDATE knowledge_chunks
                SET device_model = (
                    SELECT dm.model_name
                    FROM knowledge_documents kd
                    JOIN device_models dm ON dm.id = kd.device_model_id
                    WHERE kd.id = knowledge_chunks.document_id
                )
                WHERE device_model IS NULL
                  AND EXISTS (
                    SELECT 1 FROM knowledge_documents kd2
                    WHERE kd2.id = knowledge_chunks.document_id
                      AND kd2.device_model_id IS NOT NULL
                  )
                """
            )

    # PostgreSQL 专属：pg_trgm 词项通道索引（SQLite 无此扩展，跳过）
    if op.get_bind().dialect.name == "postgresql":
        op.execute("CREATE EXTENSION IF NOT EXISTS pg_trgm")
        op.execute(
            "CREATE INDEX IF NOT EXISTS idx_kchunk_content_trgm "
            "ON knowledge_chunks USING gin (content gin_trgm_ops)"
        )


def downgrade():
    if op.get_bind().dialect.name == "postgresql":
        op.execute("DROP INDEX IF EXISTS idx_kchunk_content_trgm")
    if _has_table("rag_retrieval_traces"):
        op.drop_table("rag_retrieval_traces")
    # 索引引用了待删列，SQLite 不允许直接 DROP COLUMN，先删索引
    # （含 ORM index=True 建的 ix_knowledge_chunks_* 单列索引）
    drop_cols = {name for name, _ in _CHUNK_COLUMNS}
    insp = sa.inspect(op.get_bind())
    if insp.has_table("knowledge_chunks"):
        for idx in insp.get_indexes("knowledge_chunks"):
            if drop_cols & set(idx.get("column_names") or []):
                op.drop_index(idx["name"], table_name="knowledge_chunks")
    existing = _columns("knowledge_chunks")
    for name, _col in reversed(_CHUNK_COLUMNS):
        if name in existing:
            op.drop_column("knowledge_chunks", name)
