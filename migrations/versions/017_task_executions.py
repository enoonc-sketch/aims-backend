"""后台任务执行持久化表 background_task_executions（阶段 F，任务书第十一章）

Revision ID: 017_task_executions
Revises: 016_diagnosis_confirm

- 新表 background_task_executions：任务幂等键/状态机/重试/超时/执行留痕。
- 与 013/015/016 相同：001_initial 按当前模型 create_all，全新库已带此表；
  迁移必须幂等（has_table 守卫）。
"""
from alembic import op
import sqlalchemy as sa

revision = "017_task_executions"
down_revision = "016_diagnosis_confirm"
branch_labels = None
depends_on = None

_TABLE = "background_task_executions"


def upgrade():
    insp = sa.inspect(op.get_bind())
    if insp.has_table(_TABLE):
        return
    op.create_table(
        _TABLE,
        sa.Column("id", sa.Integer(), primary_key=True),
        sa.Column("task_id", sa.String(64), nullable=False, unique=True),
        sa.Column("idempotency_key", sa.String(128), nullable=False),
        sa.Column("task_name", sa.String(64), nullable=False),
        sa.Column("status", sa.String(24), nullable=False, server_default="Pending"),
        sa.Column("retry_count", sa.Integer(), nullable=False, server_default="0"),
        sa.Column("max_retries", sa.Integer(), nullable=False, server_default="3"),
        sa.Column("timeout_sec", sa.Integer(), nullable=False, server_default="300"),
        sa.Column("execution_host", sa.String(128), nullable=False, server_default=""),
        sa.Column("parameters", sa.JSON(), nullable=True),
        sa.Column("error_message", sa.Text(), nullable=True),
        sa.Column("start_time", sa.DateTime(timezone=True), nullable=True),
        sa.Column("end_time", sa.DateTime(timezone=True), nullable=True),
        sa.Column("duration_ms", sa.Integer(), nullable=True),
        sa.Column("created_at", sa.DateTime(timezone=True), server_default=sa.func.now()),
    )
    op.create_index("ix_background_task_executions_task_id", _TABLE, ["task_id"], unique=True)
    op.create_index("ix_background_task_executions_idempotency_key", _TABLE, ["idempotency_key"])
    op.create_index("ix_background_task_executions_task_name", _TABLE, ["task_name"])
    op.create_index("ix_background_task_executions_status", _TABLE, ["status"])
    op.create_index("idx_bg_task_name_status", _TABLE, ["task_name", "status"])
    op.create_index("idx_bg_task_idempotency", _TABLE, ["idempotency_key", "status"])


def downgrade():
    insp = sa.inspect(op.get_bind())
    if insp.has_table(_TABLE):
        op.drop_table(_TABLE)
