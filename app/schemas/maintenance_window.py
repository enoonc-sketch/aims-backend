from __future__ import annotations

from datetime import datetime
from typing import Annotated, Literal, Optional

from pydantic import BaseModel, Field, StringConstraints, model_validator

from app.models.maintenance_window import MAX_WINDOW_MINUTES


class WindowCreate(BaseModel):
    device_id: int
    component_name: Optional[str] = Field(None, max_length=100, description="留空 = 整台设备")
    kind: Literal["maintenance", "calibration", "other"] = "maintenance"
    # 先去掉首尾空白再校验长度：只含空格的"原因"不算数
    reason: Annotated[str, StringConstraints(strip_whitespace=True, min_length=2, max_length=500)] = Field(
        ..., description="必填：为什么要屏蔽（审计要用）"
    )
    start_time: Optional[datetime] = Field(None, description="缺省 = 现在；可以是将来的时间（预约）")
    end_time: Optional[datetime] = Field(None, description="到期时间；与 duration_minutes 二选一")
    duration_minutes: Optional[int] = Field(None, ge=1, le=MAX_WINDOW_MINUTES)
    work_order_id: Optional[int] = None

    @model_validator(mode="after")
    def _exactly_one_end(self):
        if (self.end_time is None) == (self.duration_minutes is None):
            raise ValueError("end_time 与 duration_minutes 必须且只能给一个（维护窗口必须有到期时间）")
        return self


class WindowOut(BaseModel):
    id: int
    device_id: int
    device_code: Optional[str] = None
    component_name: Optional[str] = None
    kind: str
    reason: str
    start_time: datetime
    end_time: datetime
    ended_at: Optional[datetime] = None
    status: str                       # scheduled / active / expired / ended
    suppressed_breaches: int = 0      # 窗口内被压制的越限读数次数
    readings_flagged: int = 0         # 窗口内被标为 maintenance 的读数条数
    work_order_id: Optional[int] = None
    created_by: Optional[int] = None
    created_at: Optional[datetime] = None
