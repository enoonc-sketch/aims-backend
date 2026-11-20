"""fix-3 维护窗口 + 网关入库记录，并进 1.0.13（1.0.14 合并版）。

Revision ID: 014_maint_windows_ingest_log （28 字符，PostgreSQL alembic_version 上限 32）
原 fix-3 迁移 010_maint_windows_ingest_log（down_revision 009_security_hardening）改号：
1.0.13 的链已到 013_ai_traceability，010/011 已被 1.0.13 的 010_must_change_password /
011_quality_alarm_suppression 占用；本迁移接在 013 之后。

注意与原版的区别：1.0.13 的 011 已创建 maintenance_windows 表（starts_at / ends_at，
device_id/reason 可空），所以这里**不建表**，只补 fix-3 独有的 4 列
（kind / ended_at / suppressed_breaches / work_order_id）+ 索引，并新建
gateway_ingest_log 表。downgrade 只拆这 4 列与新表，绝不删 maintenance_windows。
"""
from alembic import op
import sqlalchemy as sa

# 与 007/009/010 相同：001_initial 按当前模型 create_all，全新库已包含这些结构；迁移必须幂等。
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


revision = "014_maint_windows_ingest_log"
down_revision = "013_ai_traceability"
branch_labels = None
depends_on = None


def upgrade():
    existing = _columns("maintenance_windows")
    if "kind" not in existing:
        op.add_column("maintenance_windows", sa.Column("kind", sa.String(20), nullable=False, server_default="maintenance"))
    if "ended_at" not in existing:
        op.add_column("maintenance_windows", sa.Column("ended_at", sa.DateTime(timezone=True)))
    if "suppressed_breaches" not in existing:
        op.add_column("maintenance_windows", sa.Column("suppressed_breaches", sa.Integer(), nullable=False, server_default="0"))
    if "work_order_id" not in existing:
        op.add_column("maintenance_windows", sa.Column("work_order_id", sa.Integer(), sa.ForeignKey("work_orders.id", ondelete="SET NULL")))
    if not _has_index("maintenance_windows", "idx_mwin_device_time"):
        op.create_index("idx_mwin_device_time", "maintenance_windows", ["device_id", "starts_at", "ends_at"])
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
    if _has_table("gateway_ingest_log"):
        op.drop_table("gateway_ingest_log")
    existing = _columns("maintenance_windows")
    for col in ("work_order_id", "suppressed_breaches", "ended_at", "kind"):
        if col in existing:
            op.drop_column("maintenance_windows", col)
    if _has_index("maintenance_windows", "idx_mwin_device_time"):
        op.drop_index("idx_mwin_device_time", table_name="maintenance_windows")
