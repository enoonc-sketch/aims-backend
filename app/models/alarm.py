"""Alarm domain models (2 tables)."""
from sqlalchemy import Boolean, Column, DateTime, ForeignKey, Index, Integer, Numeric, String, Text, func

from app.db.base import Base


class AlarmRule(Base):
    __tablename__ = "alarm_rules"

    id = Column(Integer, primary_key=True)
    device_id = Column(Integer, ForeignKey("devices.id", ondelete="CASCADE"))
    component_name = Column(String(100))
    rule_type = Column(String(30), nullable=False, default="threshold")
    low_limit = Column(Numeric(12, 4))
    high_limit = Column(Numeric(12, 4))
    severity = Column(String(20), nullable=False, default="warning")
    is_enabled = Column(Boolean, nullable=False, default=True)
    # ISA-18.2（1.0.13 P1）：全部默认 0 = 不启用，旧规则行为与 1.0.12 一致。
    #   deadband：回差。越限仍按限值触发；只有读数回落到 [low+deadband, high-deadband]
    #     之内才算恢复（迟滞），且仅当 deadband > 0 时恢复会自动关闭报警。
    #   delay_seconds：越限持续满这么多秒才开报警（跨批次的持续越限按库里历史回溯）。
    #   chatter_window_seconds / chatter_limit：窗口内同一规则开报警达到上限后，
    #     后续触发被抑制，只记一条 status="suppressed" 的记录（chatter_limit=0 不启用）。
    deadband = Column(Numeric(12, 4), nullable=False, default=0)
    delay_seconds = Column(Integer, nullable=False, default=0)
    chatter_window_seconds = Column(Integer, nullable=False, default=60)
    chatter_limit = Column(Integer, nullable=False, default=0)
    created_at = Column(DateTime(timezone=True), server_default=func.now())


class Alarm(Base):
    __tablename__ = "alarms"

    id = Column(Integer, primary_key=True)
    device_id = Column(Integer, ForeignKey("devices.id", ondelete="CASCADE"), nullable=False)
    rule_id = Column(Integer, ForeignKey("alarm_rules.id"))
    component_name = Column(String(100))
    # process = 工艺阈值报警; data_quality = 连续坏质量数据; comm = 通讯中断(点位长时间无数据)
    alarm_type = Column(String(20), nullable=False, default="process", server_default="process")
    severity = Column(String(20), nullable=False, default="warning")
    message = Column(Text, nullable=False)
    value = Column(Numeric(12, 4))
    status = Column(String(20), nullable=False, default="active")
    acknowledged_by = Column(Integer, ForeignKey("users.id"))
    acknowledged_at = Column(DateTime(timezone=True))
    resolved_at = Column(DateTime(timezone=True))
    # 1.0.13 P1：解决人（取当前登录用户，与 acknowledged_by 同一防伪造口径）与处理结果文本。
    resolved_by = Column(Integer, ForeignKey("users.id"))
    resolution = Column(Text)
    triggered_at = Column(DateTime(timezone=True), server_default=func.now())

    __table_args__ = (
        Index("idx_alarms_device_status", "device_id", "status"),
        Index("idx_alarms_triggered_at", "triggered_at"),
    )


class AlarmShelf(Base):
    """报警屏蔽（1.0.13 P1）：在 expires_at 之前，命中的规则/点位不新开报警。

    rule_id 与 component_name 至少填一个：只填 rule_id 则只屏蔽该规则；
    只填 component_name（点位名）则屏蔽该点位的所有规则。expires_at 为空表示
    不过期（须手动删除解除）。到期自动恢复 = 查询与判定都只认未过期的屏蔽。
    """
    __tablename__ = "alarm_shelves"

    id = Column(Integer, primary_key=True)
    rule_id = Column(Integer, ForeignKey("alarm_rules.id", ondelete="CASCADE"))
    component_name = Column(String(100))
    reason = Column(Text)
    expires_at = Column(DateTime(timezone=True))
    created_by = Column(Integer, ForeignKey("users.id"))
    created_at = Column(DateTime(timezone=True), server_default=func.now())

    __table_args__ = (Index("idx_alarm_shelves_rule", "rule_id"),)


class MaintenanceWindow(Base):
    """检修窗口（1.0.13 P1）：在 [starts_at, ends_at] 内，命中设备/点位的新报警被抑制。

    device_id 与 component_name 至少填一个：只填 device_id 则整台设备在窗口内不新开报警；
    再填 component_name 则只抑制该点位。"""
    __tablename__ = "maintenance_windows"

    id = Column(Integer, primary_key=True)
    device_id = Column(Integer, ForeignKey("devices.id", ondelete="CASCADE"))
    component_name = Column(String(100))
    # 1.0.13 的列名（starts_at / ends_at）为准；fix-3 的 start_time / end_time 在
    # API 层与服务层做映射，不另建一套列。fix-3 独有的列见下（迁移 014 补齐）。
    starts_at = Column(DateTime(timezone=True), nullable=False)
    ends_at = Column(DateTime(timezone=True), nullable=False)
    reason = Column(Text)
    kind = Column(String(20), nullable=False, default="maintenance")  # fix-3：maintenance / calibration / other
    ended_at = Column(DateTime(timezone=True))  # fix-3：提前结束的时刻；NULL = 按 ends_at 到期
    suppressed_breaches = Column(Integer, nullable=False, default=0)  # fix-3：窗口内被压制的越限读数次数
    work_order_id = Column(Integer, ForeignKey("work_orders.id", ondelete="SET NULL"))  # fix-3：关联工单
    created_by = Column(Integer, ForeignKey("users.id"))
    created_at = Column(DateTime(timezone=True), server_default=func.now())

    __table_args__ = (
        Index("idx_maintenance_windows_device", "device_id"),
        Index("idx_mwin_device_time", "device_id", "starts_at", "ends_at"),
    )
