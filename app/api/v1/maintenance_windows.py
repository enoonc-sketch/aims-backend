"""维护窗口（报警屏蔽）：标定 / 维护期间，该设备（或某个组分）的读数不触发工艺报警、不进入 AI 分析。

合并说明（1.0.14）：API 字段仍用 fix-3 的 start_time / end_time（对外契约不变），
模型列用 1.0.13 的 starts_at / ends_at。1.0.13 已有的 /alarms/maintenance-windows
（GET/POST/DELETE，见 alarms.py）继续保留，两套接口并存，见 CHANGES_1_0_14.md。

强制带原因和到期时间（最长 7 天），到期自动失效，可提前结束，创建/结束都写审计。
窗口只对**之后入库**的读数生效（不回溯改写已入库的数据）。
"""
from __future__ import annotations

from datetime import datetime, timedelta, timezone
from typing import Optional

from fastapi import APIRouter, Depends, HTTPException, Query
from sqlalchemy import func, select
from sqlalchemy.orm import Session

from app.api.deps import get_current_user, get_db, require_permission
from app.models.device import Device, DeviceComponent
from app.models.maintenance import WorkOrder
from app.models.maintenance_window import MAX_WINDOW_MINUTES  # noqa: F401
from app.models.alarm import MaintenanceWindow  # 统一模型（1.0.13 位置）
from app.models.measurement import Measurement
from app.models.system import User
from app.schemas.maintenance_window import WindowCreate, WindowOut
from app.services import maintenance_window as mw
from app.services.audit import record_audit

router = APIRouter(prefix="/maintenance/windows", tags=["Maintenance Windows"])

_BACKDATE_TOLERANCE = timedelta(minutes=5)      # 容忍客户端与服务器的时钟偏差


def _out(db: Session, w: MaintenanceWindow, now: datetime) -> WindowOut:
    device = db.get(Device, w.device_id)
    stmt = select(func.count()).select_from(Measurement).where(
        Measurement.device_id == w.device_id,
        Measurement.quality == "maintenance",
        Measurement.time >= mw.aware(w.starts_at),
        Measurement.time < mw.effective_end(w),
    )
    if w.component_name:
        stmt = stmt.where(Measurement.component_name == w.component_name)
    return WindowOut(
        id=w.id, device_id=w.device_id, device_code=device.device_code if device else None,
        component_name=w.component_name, kind=w.kind, reason=w.reason,
        start_time=mw.aware(w.starts_at), end_time=mw.aware(w.ends_at), ended_at=mw.aware(w.ended_at),
        status=mw.status_of(w, now), suppressed_breaches=int(w.suppressed_breaches or 0),
        readings_flagged=int(db.scalar(stmt) or 0), work_order_id=w.work_order_id,
        created_by=w.created_by, created_at=mw.aware(w.created_at),
    )


@router.post("", response_model=WindowOut, status_code=201)
def create_window(payload: WindowCreate, db: Session = Depends(get_db), user: User = Depends(require_permission("maintenance.create"))):
    now = datetime.now(timezone.utc)
    device = db.get(Device, payload.device_id)
    if device is None:
        raise HTTPException(status_code=404, detail="Device not found")
    if payload.component_name and db.scalar(
        select(DeviceComponent.id).where(
            DeviceComponent.device_id == device.id, DeviceComponent.component_name == payload.component_name
        )
    ) is None:
        raise HTTPException(status_code=422, detail=f"设备 {device.device_code} 没有组分 {payload.component_name}")
    if payload.work_order_id is not None and db.get(WorkOrder, payload.work_order_id) is None:
        raise HTTPException(status_code=422, detail="Work order not found")

    start = mw.aware(payload.start_time) or now
    if start < now - _BACKDATE_TOLERANCE:
        raise HTTPException(status_code=422, detail="开始时间不能早于现在：维护窗口不回溯已入库的数据")
    end = mw.aware(payload.end_time) or start + timedelta(minutes=payload.duration_minutes)
    if end <= start:
        raise HTTPException(status_code=422, detail="到期时间必须晚于开始时间")
    if end - start > timedelta(minutes=MAX_WINDOW_MINUTES):
        raise HTTPException(status_code=422, detail="维护窗口最长 7 天；更长的检修请分段登记")

    w = MaintenanceWindow(
        device_id=device.id, component_name=payload.component_name or None, kind=payload.kind,
        reason=payload.reason.strip(), starts_at=start, ends_at=end,
        work_order_id=payload.work_order_id, created_by=user.id,
    )
    db.add(w)
    db.flush()
    record_audit(
        db, user_id=user.id, action="maintenance_window.create", entity="maintenance_window", entity_id=w.id,
        detail={"device": device.device_code, "component": w.component_name, "kind": w.kind, "reason": w.reason,
                "start": start.isoformat(), "end": end.isoformat()},
    )
    db.commit()
    db.refresh(w)
    return _out(db, w, now)


@router.get("", response_model=list[WindowOut])
def list_windows(
    device_id: Optional[int] = None,
    include_ended: bool = Query(False, description="同时返回已到期/已结束的窗口"),
    limit: int = Query(100, ge=1, le=500),
    db: Session = Depends(get_db),
):
    now = datetime.now(timezone.utc)
    stmt = select(MaintenanceWindow)
    if device_id is not None:
        stmt = stmt.where(MaintenanceWindow.device_id == device_id)
    if not include_ended:
        stmt = stmt.where(func.coalesce(MaintenanceWindow.ended_at, MaintenanceWindow.ends_at) > now)
        # 1.0.14 修复：已取消的预约窗口（end_window 把 ended_at 置为 starts_at，
        # 在未来）会被上一条条件放行，但 status_of 已报 ended——默认列表里不应出现。
        stmt = stmt.where(
            (MaintenanceWindow.ended_at.is_(None)) | (MaintenanceWindow.ended_at > MaintenanceWindow.starts_at)
        )
    rows = db.scalars(stmt.order_by(MaintenanceWindow.starts_at.desc()).limit(limit)).all()
    return [_out(db, w, now) for w in rows]


@router.post("/{window_id}/end", response_model=WindowOut)
def end_window(window_id: int, db: Session = Depends(get_db), user: User = Depends(require_permission("maintenance.close"))):
    """提前结束（生效中）或取消（尚未开始）一个窗口；之后入库的读数恢复正常评估。"""
    w = db.get(MaintenanceWindow, window_id)
    if w is None:
        raise HTTPException(status_code=404, detail="Maintenance window not found")
    now = datetime.now(timezone.utc)
    st = mw.status_of(w, now)
    if st in ("expired", "ended"):
        raise HTTPException(status_code=409, detail="该窗口已经结束")
    w.ended_at = mw.aware(w.starts_at) if st == "scheduled" else now
    record_audit(
        db, user_id=user.id, action="maintenance_window.end", entity="maintenance_window", entity_id=w.id,
        detail={"was": st, "suppressed_breaches": int(w.suppressed_breaches or 0)},
    )
    db.commit()
    db.refresh(w)
    return _out(db, w, now)
