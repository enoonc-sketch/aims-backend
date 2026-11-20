"""维护窗口（报警屏蔽）与网关入库记录。

合并说明（1.0.14）：MaintenanceWindow 模型本身在 app/models/alarm.py（1.0.13 的
位置），这里只放 fix-3 带来的 GatewayIngestLog、窗口常量，并把 MaintenanceWindow
重新导出——fix-3 的服务/测试/迁移里 `from app.models.maintenance_window import
MaintenanceWindow` 的写法继续可用。统一后的表用 1.0.13 的列名 starts_at / ends_at，
fix-3 的 kind / ended_at / suppressed_breaches / work_order_id 已并进同一张表。
"""
from sqlalchemy import Boolean, Column, DateTime, ForeignKey, Index, Integer, func

from app.db.base import Base
from app.models.alarm import MaintenanceWindow  # noqa: F401  (re-export，统一模型见 alarm.py)

WINDOW_KINDS = ("maintenance", "calibration", "other")
MAX_WINDOW_MINUTES = 7 * 24 * 60


class GatewayIngestLog(Base):
    """每次 /communication/ingest 留一行（收到多少、重复多少、最老/最新点位时间、是否补传），
    断线补传才看得见"补了多少、延迟多久"。"""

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
