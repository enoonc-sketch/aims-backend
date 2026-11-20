"""AI 诊断可追溯：ai_diagnoses 加 model_version / rule_pack_version（字符串快照）

Revision ID: 013_ai_traceability
"""
from alembic import op
import sqlalchemy as sa

revision = "013_ai_traceability"
down_revision = "012_calibration_flow"
branch_labels = None
depends_on = None


def _missing_columns():
    insp = sa.inspect(op.get_bind())
    if not insp.has_table("ai_diagnoses"):
        return []
    existing = {c["name"] for c in insp.get_columns("ai_diagnoses")}
    return [c for c in ("model_version", "rule_pack_version") if c not in existing]


def upgrade():
    # 幂等：001_initial 按当前模型 create_all，全新库已带这两列；
    # 旧库升级时才补列。列允许空，兼容 1.0.13 之前已落库的旧诊断行。
    for col in _missing_columns():
        op.add_column("ai_diagnoses", sa.Column(col, sa.String(50), nullable=True))


def downgrade():
    insp = sa.inspect(op.get_bind())
    if not insp.has_table("ai_diagnoses"):
        return
    existing = {c["name"] for c in insp.get_columns("ai_diagnoses")}
    for col in ("model_version", "rule_pack_version"):
        if col in existing:
            op.drop_column("ai_diagnoses", col)
