from datetime import datetime
from typing import Optional

from pydantic import BaseModel, Field


class CommTestRequest(BaseModel):
    host: str = Field(..., description="IP 地址或主机名")
    port: Optional[int] = Field(None, description="端口，留空则按协议使用默认端口")
    protocol: Optional[str] = Field(None, description="通讯协议，如 Modbus TCP / MQTT / OPC UA")
    timeout: float = Field(3.0, ge=0.5, le=15, description="超时时间（秒）")


class CommTestResult(BaseModel):
    success: bool
    latency_ms: Optional[float] = None
    message: str
    detail: Optional[str] = None


class IngestPoint(BaseModel):
    tag_address: str = Field(..., description="TAG 上配置的 tag_address(Modbus 寄存器 / OPC 节点 ID …)")
    value: float
    time: Optional[datetime] = Field(None, description="采集时间; 缺省为服务端收到的时刻(按实时数据处理)")
    quality: str = Field("good", description="设备/网关自己给的质量: good / uncertain / bad")


class GatewayIngestIn(BaseModel):
    gateway_code: str
    points: list[IngestPoint] = Field(..., min_length=1, max_length=5000)
    backfill: Optional[bool] = Field(
        None,
        description="断线补传 / 历史回放。true=是；false=强制按实时处理；缺省=自动判断"
                    "（这批读数里最新的一条也早于 INGEST_LIVE_WINDOW_MINUTES 就算补传）。"
                    "补传不做\"时间戳过旧\"判断、不会因为收到旧数据就关闭通讯中断报警、也不会把离线设备置为在线。",
    )


class GatewayIngestOut(BaseModel):
    gateway_code: str
    accepted: int
    duplicates_skipped: int = 0
    unmapped_addresses: list[str] = Field(default_factory=list, description="该网关下没有任何 TAG 绑定的地址(未入库)")
    quality: dict = Field(default_factory=dict)
    alarms_created: int = 0
    data_quality_alarms_created: int = 0
    comm_alarms_resolved: int = 0
    work_orders_created: int = 0
    backfill: bool = False
    spooled: int = Field(0, description="主库写入失败转入服务端本地缓冲的条数（恢复后自动重放，不算丢失）")
    oldest_point_time: Optional[datetime] = None
    newest_point_time: Optional[datetime] = None
    lag_seconds: Optional[int] = Field(None, description="服务端收到时刻 - 这批读数里最新一条的时间")


class GatewaySyncStatus(BaseModel):
    gateway_code: str
    gateway_status: Optional[str] = None
    last_heartbeat: Optional[datetime] = None
    hours: int
    batches: int = 0
    backfill_batches: int = 0
    points_accepted: int = 0
    points_backfilled: int = 0
    duplicates_skipped: int = 0
    last_ingest_at: Optional[datetime] = None
    newest_point_time: Optional[datetime] = None
    lag_seconds: Optional[int] = Field(None, description="现在 - 最新一条读数的时间；持续偏大说明采集端还有数据没补上来")
    oldest_backfilled_point: Optional[datetime] = None


class StaleScanOut(BaseModel):
    stale_minutes: int
    checked_tags: int
    stale_tags: list[dict] = Field(default_factory=list)
    never_reported_tags: int = 0
    comm_alarms_created: int = 0
    comm_alarms_suppressed: int = 0       # 因处于维护/标定窗口而没有开的通讯中断报警
    gateways_marked_offline: list[str] = Field(default_factory=list)
    devices_marked_offline: list[str] = Field(default_factory=list)
