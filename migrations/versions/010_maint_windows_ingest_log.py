"""maintenance windows (alarm suppression) + gateway ingest log (store-and-forward visibility)
Revision ID: 010_maint_windows_ingest_log
"""
from alembic import op
import sqlalchemy as sa

# 与 007/009 相同：001_initial 按当前模型 create_all，全新库已包含这两张表；迁移必须幂等。
def _has_table(name):
    return sa.inspect(op.get_bind()).has_table(name)


def _has_index(table, name):
    insp = sa.inspect(op.get_bind())
    return insp.has_table(table) and any(i["name"] == name for i in insp.get_indexes(table))


revision = "010_maint_windows_ingest_log"
down_revision = "009_security_hardening"
branch_labels = None
depends_on = None


def upgrade():
    if not _has_table("maintenance_windows"):
        op.create_table(
            "maintenance_windows",
            sa.Column("id", sa.Integer(), primary_key=True),
            sa.Column("device_id", sa.Integer(), sa.ForeignKey("devices.id", ondelete="CASCADE"), nullable=False),
            sa.Column("component_name", sa.String(100)),
            sa.Column("kind", sa.String(20), nullable=False, server_default="maintenance"),
            sa.Column("reason", sa.Text(), nullable=False),
            sa.Column("start_time", sa.DateTime(timezone=True), nullable=False),
            sa.Column("end_time", sa.DateTime(timezone=True), nullable=False),
            sa.Column("ended_at", sa.DateTime(timezone=True)),
            sa.Column("suppressed_breaches", sa.Integer(), nullable=False, server_default="0"),
            sa.Column("work_order_id", sa.Integer(), sa.ForeignKey("work_orders.id", ondelete="SET NULL")),
            sa.Column("created_by", sa.Integer(), sa.ForeignKey("users.id")),
            sa.Column("created_at", sa.DateTime(timezone=True), server_default=sa.func.now()),
        )
    if not _has_index("maintenance_windows", "idx_mwin_device_time"):
        op.create_index("idx_mwin_device_time", "maintenance_windows", ["device_id", "start_time", "end_time"])
    if not _has_table("gateway_ingest_log"):
        op.create_table(
            "gateway_ingest_log",
            sa.Column("id", sa.Integer(), primary_key=True),
            sa.Column("gateway_id", sa.Integer(), sa.ForeignKey("gateways.id", ondelete="CASCADE"), nullable=False),
            sa.Column("received_at", sa.DateTime(timezone=True), nullable=False),
            sa.Column("points_received", sa.Integer(), nullable=False, server_default="0"),
            sa.Column("accepted", sa.Integer(), nullable=False, server_default="0"),
            sa.Column("duplicates_skipped", sa.Integer(), nullable=False, server_default="0"),
            sa.Column("unmapped", sa.Integer(), nullable=False, server_default="0"),
            sa.Column("oldest_point_time", sa.DateTime(timezone=True)),
            sa.Column("newest_point_time", sa.DateTime(timezone=True)),
            sa.Column("is_backfill", sa.Boolean(), nullable=False, server_default=sa.false()),
        )
    if not _has_index("gateway_ingest_log", "idx_ingestlog_gw_time"):
        op.create_index("idx_ingestlog_gw_time", "gateway_ingest_log", ["gateway_id", "received_at"])


def downgrade():
    for t in ("gateway_ingest_log", "maintenance_windows"):
        if _has_table(t):
            op.drop_table(t)
