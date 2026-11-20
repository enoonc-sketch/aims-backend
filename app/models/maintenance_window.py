"""维护窗口（报警屏蔽）与网关入库记录。

维护窗口：分析仪在标定 / 维护期间读数本来就不准，这段数据不该触发工艺报警、也不该喂给 AI。
按 ISA-18.2 的做法，屏蔽必须**有原因、有到期时间、有人负责、可追溯**——所以窗口强制带 reason 和
end_time（最长 7 天），到期自动失效，不会"屏蔽了就忘"；屏蔽期间被压制的越限次数也记在窗口上。

网关入库记录：每次 /communication/ingest 留一行（收到多少、重复多少、最老/最新点位时间、是否补传），
断线补传才看得见"补了多少、延迟多久"。
"""
from sqlalchemy import Boolean, Column, DateTime, ForeignKey, Index, Integer, String, Text, func

from app.db.base import Base

WINDOW_KINDS = ("maintenance", "calibration", "other")
MAX_WINDOW_MINUTES = 7 * 24 * 60


class MaintenanceWindow(Base):
    __tablename__ = "maintenance_windows"

    id = Column(Integer, primary_key=True)
    device_id = Column(Integer, ForeignKey("devices.id", ondelete="CASCADE"), nullable=False)
    component_name = Column(String(100))                      # NULL = 整台设备
    kind = Column(String(20), nullable=False, default="maintenance")
    reason = Column(Text, nullable=False)
    start_time = Column(DateTime(timezone=True), nullable=False)
    end_time = Column(DateTime(timezone=True), nullable=False)
    ended_at = Column(DateTime(timezone=True))                 # 提前结束的时刻; NULL = 按 end_time 到期
    suppressed_breaches = Column(Integer, nullable=False, default=0)   # 窗口内被压制的越限读数次数
    work_order_id = Column(Integer, ForeignKey("work_orders.id", ondelete="SET NULL"))
    created_by = Column(Integer, ForeignKey("users.id"))
    created_at = Column(DateTime(timezone=True), server_default=func.now())

    __table_args__ = (Index("idx_mwin_device_time", "device_id", "start_time", "end_time"),)


class GatewayIngestLog(Base):
    __tablename__ = "gateway_ingest_log"

    id = Column(Integer, primary_key=True)
    gateway_id = Column(Integer, ForeignKey("gateways.id", ondelete="CASCADE"), nullable=False)
    received_at = Column(DateTime(timezone=True), nullable=False)
    points_received = Column(Integer, nullable=False, default=0)
    accepted = Column(Integer, nullable=False, default=0)
    duplicates_skipped = Column(Integer, nullable=False, default=0)
    unmapped = Column(Integer, nullable=False, default=0)
    oldest_point_time = Column(DateTime(timezone=True))
    newest_point_time = Column(DateTime(timezone=True))
    is_backfill = Column(Boolean, nullable=False, default=False)

    __table_args__ = (Index("idx_ingestlog_gw_time", "gateway_id", "received_at"),)
