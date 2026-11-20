"""标定流程（1.0.13 P2）：Device.next_due + 标定记录的标准气/前后偏差字段
Revision ID: 012_calibration_flow
"""
from alembic import op
import sqlalchemy as sa

revision = "012_calibration_flow"
down_revision = "011_quality_alarm_suppression"
branch_labels = None
depends_on = None


def _has_column(table, column):
    insp = sa.inspect(op.get_bind())
    return insp.has_table(table) and any(c["name"] == column for c in insp.get_columns(table))


def upgrade():
    # 幂等：001_initial 按当前模型 create_all，全新库已带这些列。
    if not _has_column("devices", "next_due"):
        op.add_column("devices", sa.Column("next_due", sa.Date(), nullable=True))
    for col in (
        sa.Column("gas_batch", sa.String(100), nullable=True),
        sa.Column("gas_concentration", sa.Numeric(12, 4), nullable=True),
        sa.Column("gas_expires_at", sa.Date(), nullable=True),
        sa.Column("deviation_before", sa.Numeric(10, 4), nullable=True),
        sa.Column("deviation_after", sa.Numeric(10, 4), nullable=True),
    ):
        if not _has_column("device_calibration_records", col.name):
            op.add_column("device_calibration_records", col)


def downgrade():
    for col in ("deviation_after", "deviation_before", "gas_expires_at", "gas_concentration", "gas_batch"):
        if _has_column("device_calibration_records", col):
            op.drop_column("device_calibration_records", col)
    if _has_column("devices", "next_due"):
        op.drop_column("devices", "next_due")
