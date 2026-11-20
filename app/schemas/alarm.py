from datetime import datetime
from typing import Optional

from pydantic import BaseModel, ConfigDict


class AlarmOut(BaseModel):
    model_config = ConfigDict(from_attributes=True)
    id: int
    device_id: int
    rule_id: Optional[int] = None
    component_name: Optional[str] = None
    alarm_type: str = "process"
    severity: str
    message: str
    value: Optional[float] = None
    status: str
    acknowledged_by: Optional[int] = None
    acknowledged_at: Optional[datetime] = None
    resolved_at: Optional[datetime] = None
    resolved_by: Optional[int] = None
    resolution: Optional[str] = None
    triggered_at: datetime


class AlarmCreate(BaseModel):
    device_id: int
    component_name: Optional[str] = None
    severity: str = "warning"
    message: str
    value: Optional[float] = None


class AlarmAck(BaseModel):
    """报警确认（兼容旧客户端）。user_id 不再被采信：确认人一律取当前登录用户，
    否则任何登录用户都能伪造"谁确认了这条报警"（审计完整性问题）。"""

    user_id: Optional[int] = None


class AlarmResolve(BaseModel):
    """报警解决：处理结果文本（可选）；解决人一律取当前登录用户。"""

    resolution: Optional[str] = None


class AlarmRuleOut(BaseModel):
    model_config = ConfigDict(from_attributes=True)
    id: int
    device_id: Optional[int] = None
    component_name: Optional[str] = None
    rule_type: str
    low_limit: Optional[float] = None
    high_limit: Optional[float] = None
    severity: str
    is_enabled: bool
    deadband: float = 0
    delay_seconds: int = 0
    chatter_window_seconds: int = 60
    chatter_limit: int = 0


class AlarmRuleCreate(BaseModel):
    device_id: int
    component_name: str
    rule_type: str = "threshold"
    low_limit: Optional[float] = None
    high_limit: Optional[float] = None
    severity: str = "warning"
    deadband: float = 0
    delay_seconds: int = 0
    chatter_window_seconds: int = 60
    chatter_limit: int = 0


class AlarmShelfCreate(BaseModel):
    rule_id: Optional[int] = None
    component_name: Optional[str] = None
    reason: Optional[str] = None
    expires_at: Optional[datetime] = None


class AlarmShelfOut(BaseModel):
    model_config = ConfigDict(from_attributes=True)
    id: int
    rule_id: Optional[int] = None
    component_name: Optional[str] = None
    reason: Optional[str] = None
    expires_at: Optional[datetime] = None
    created_by: Optional[int] = None
    created_at: Optional[datetime] = None


class MaintenanceWindowCreate(BaseModel):
    device_id: Optional[int] = None
    component_name: Optional[str] = None
    starts_at: datetime
    ends_at: datetime
    reason: Optional[str] = None


class MaintenanceWindowOut(BaseModel):
    model_config = ConfigDict(from_attributes=True)
    id: int
    device_id: Optional[int] = None
    component_name: Optional[str] = None
    starts_at: datetime
    ends_at: datetime
    reason: Optional[str] = None
    # 1.0.14：fix-3 并进同一张表的列（只读展示；写入口仍走 /maintenance/windows）
    kind: str = "maintenance"
    ended_at: Optional[datetime] = None
    suppressed_breaches: int = 0
    work_order_id: Optional[int] = None
    created_by: Optional[int] = None
    created_at: Optional[datetime] = None


class AlarmHourBucket(BaseModel):
    hour: str
    count: int


class AlarmTopComponent(BaseModel):
    device_id: Optional[int] = None
    component_name: Optional[str] = None
    count: int


class AlarmStatsOut(BaseModel):
    hourly: list[AlarmHourBucket]
    top_components: list[AlarmTopComponent]
