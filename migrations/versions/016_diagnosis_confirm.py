"""AI 诊断人工确认闭环：ai_diagnoses 加确认字段（阶段 C，DiagnosisResult 契约）

Revision ID: 016_diagnosis_confirm
Revises: 015_rag_2_0

- confirm_status / confirmed_by / confirmed_cause / repair_verification_result
  四列，全部允许空（旧诊断行 = 待审核）。
- 与 013/015 相同：001_initial 按当前模型 create_all，全新库已带这些列；
  迁移必须幂等（逐列守卫）。
"""
from alembic import op
import sqlalchemy as sa

revision = "016_diagnosis_confirm"
down_revision = "015_rag_2_0"
branch_labels = None
depends_on = None

_COLUMNS = [
    ("confirm_status", sa.Column("confirm_status", sa.String(20), nullable=True)),
    ("confirmed_by", sa.Column("confirmed_by", sa.String(100), nullable=True)),
    ("confirmed_cause", sa.Column("confirmed_cause", sa.Text(), nullable=True)),
    ("repair_verification_result", sa.Column("repair_verification_result", sa.Text(), nullable=True)),
]


def _existing_columns():
    insp = sa.inspect(op.get_bind())
    if not insp.has_table("ai_diagnoses"):
        return set()
    return {c["name"] for c in insp.get_columns("ai_diagnoses")}


def upgrade():
    existing = _existing_columns()
    for name, col in _COLUMNS:
        if name not in existing:
            op.add_column("ai_diagnoses", col)


def downgrade():
    existing = _existing_columns()
    for name, _col in _COLUMNS:
        if name in existing:
            op.drop_column("ai_diagnoses", name)
