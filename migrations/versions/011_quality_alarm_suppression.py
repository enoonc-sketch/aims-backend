"""1.0.13 P1 — 质量标记扩展 + ISA-18.2 报警抑制 + 屏蔽/检修窗口 + 报警统计/责任人
Revision ID: 011_quality_alarm_suppression
"""
from alembic import op
import sqlalchemy as sa

revision = "011_quality_alarm_suppression"
down_revision = "010_must_change_password"
branch_labels = None
depends_on = None


def _columns(table):
    insp = sa.inspect(op.get_bind())
    if not insp.has_table(table):
        return set()
    return {c["name"] for c in insp.get_columns(table)}


def _has_table(table):
    return sa.inspect(op.get_bind()).has_table(table)


def upgrade():
    # alarm_rules：ISA-18.2 字段（全带 server_default，旧规则缺省即 1.0.12 行为）
    existing = _columns("alarm_rules")
    if "deadband" not in existing:
        op.add_column("alarm_rules", sa.Column("deadband", sa.Numeric(12, 4), nullable=False,
                                               server_default="0"))
    if "delay_seconds" not in existing:
        op.add_column("alarm_rules", sa.Column("delay_seconds", sa.Integer(), nullable=False,
                                               server_default="0"))
    if "chatter_window_seconds" not in existing:
        op.add_column("alarm_rules", sa.Column("chatter_window_seconds", sa.Integer(), nullable=False,
                                               server_default="60"))
    if "chatter_limit" not in existing:
        op.add_column("alarm_rules", sa.Column("chatter_limit", sa.Integer(), nullable=False,
                                               server_default="0"))
    # alarms：解决人 + 处理结果
    existing = _columns("alarms")
    if "resolved_by" not in existing:
        op.add_column("alarms", sa.Column("resolved_by", sa.Integer(),
                                          sa.ForeignKey("users.id")))
    if "resolution" not in existing:
        op.add_column("alarms", sa.Column("resolution", sa.Text()))
    # measurements.quality：String(20) 已容得下 calibrating / maintenance / comm_lost
    # （均为 11 字符以内），无需改列宽；001 建表无 CHECK 约束，无需放宽。
    # 新表：报警屏蔽 / 检修窗口（全新库 create_all 已建，幂等跳过）
    if not _has_table("alarm_shelves"):
        op.create_table(
            "alarm_shelves",
            sa.Column("id", sa.Integer(), primary_key=True),
            sa.Column("rule_id", sa.Integer(), sa.ForeignKey("alarm_rules.id", ondelete="CASCADE")),
            sa.Column("component_name", sa.String(100)),
            sa.Column("reason", sa.Text()),
            sa.Column("expires_at", sa.DateTime(timezone=True)),
            sa.Column("created_by", sa.Integer(), sa.ForeignKey("users.id")),
            sa.Column("created_at", sa.DateTime(timezone=True), server_default=sa.func.now()),
        )
        op.create_index("idx_alarm_shelves_rule", "alarm_shelves", ["rule_id"])
    if not _has_table("maintenance_windows"):
        op.create_table(
            "maintenance_windows",
            sa.Column("id", sa.Integer(), primary_key=True),
            sa.Column("device_id", sa.Integer(), sa.ForeignKey("devices.id", ondelete="CASCADE")),
            sa.Column("component_name", sa.String(100)),
            sa.Column("starts_at", sa.DateTime(timezone=True), nullable=False),
            sa.Column("ends_at", sa.DateTime(timezone=True), nullable=False),
            sa.Column("reason", sa.Text()),
            sa.Column("created_by", sa.Integer(), sa.ForeignKey("users.id")),
            sa.Column("created_at", sa.DateTime(timezone=True), server_default=sa.func.now()),
        )
        op.create_index("idx_maintenance_windows_device", "maintenance_windows", ["device_id"])


def downgrade():
    if _has_table("maintenance_windows"):
        op.drop_table("maintenance_windows")
    if _has_table("alarm_shelves"):
        op.drop_table("alarm_shelves")
    existing = _columns("alarms")
    if "resolution" in existing:
        op.drop_column("alarms", "resolution")
    if "resolved_by" in existing:
        op.drop_column("alarms", "resolved_by")
    existing = _columns("alarm_rules")
    for col in ("chatter_limit", "chatter_window_seconds", "delay_seconds", "deadband"):
        if col in existing:
            op.drop_column("alarm_rules", col)
