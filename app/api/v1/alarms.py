"""Alarms API — list, acknowledge, resolve alarms; manage alarm rules."""
from datetime import datetime, timedelta, timezone
from typing import Optional

from fastapi import APIRouter, Depends, HTTPException, Query
from sqlalchemy import func, select
from sqlalchemy.orm import Session

from app.api.deps import get_current_user, get_db, require_permission
from app.api.pagination import LimitQuery, SkipQuery
from app.models.alarm import Alarm, AlarmRule, AlarmShelf, MaintenanceWindow
from app.models.device import Device
from app.models.system import User
from app.schemas.ai import DiagnosisOut
from app.schemas.alarm import (
    AlarmAck, AlarmCreate, AlarmOut, AlarmResolve, AlarmRuleCreate, AlarmRuleOut,
    AlarmShelfCreate, AlarmShelfOut, AlarmStatsOut,
    MaintenanceWindowCreate, MaintenanceWindowOut,
)

router = APIRouter(prefix="/alarms", tags=["Alarms"])


@router.get("", response_model=list[AlarmOut])
def list_alarms(
    db: Session = Depends(get_db),
    device_id: Optional[int] = None,
    status: Optional[str] = Query(None, description="active/acknowledged/resolved"),
    severity: Optional[str] = Query(None, description="critical/warning/normal"),
    skip: int = SkipQuery,
    limit: int = LimitQuery(100),
):
    stmt = select(Alarm)
    if device_id:
        stmt = stmt.where(Alarm.device_id == device_id)
    if status:
        stmt = stmt.where(Alarm.status == status)
    if severity:
        stmt = stmt.where(Alarm.severity == severity)
    stmt = stmt.order_by(Alarm.triggered_at.desc()).offset(skip).limit(limit)
    return db.scalars(stmt).all()


@router.post("", response_model=AlarmOut, status_code=201)
def create_alarm(payload: AlarmCreate, db: Session = Depends(get_db), user: User = Depends(require_permission("alarm.write"))):
    alarm = Alarm(**payload.model_dump())
    db.add(alarm)
    db.flush()  # get alarm.id before the diagnosis / work-order hook
    # 手动建的报警和阈值触发的报警走同一条链: AI诊断 -> 知识库 -> 工单
    from app.services import data_chain
    data_chain.on_alarm_created(db, alarm)
    db.commit()
    db.refresh(alarm)
    return alarm


@router.post("/{alarm_id}/acknowledge", response_model=AlarmOut)
def acknowledge_alarm(
    alarm_id: int,
    payload: AlarmAck | None = None,
    db: Session = Depends(get_db),
    # P0（1.0.13）：确认报警须有 alarm.ack（operator 可，viewer 不可）。
    user: User = Depends(require_permission("alarm.ack")),
):
    """确认报警。确认人取当前登录用户（不接受客户端自报 user_id，防止伪造审计记录）。"""
    alarm = db.get(Alarm, alarm_id)
    if not alarm:
        raise HTTPException(status_code=404, detail="Alarm not found")
    alarm.status = "acknowledged"
    alarm.acknowledged_by = user.id
    alarm.acknowledged_at = datetime.now(timezone.utc)
    db.commit()
    db.refresh(alarm)
    return alarm


@router.post("/{alarm_id}/resolve", response_model=AlarmOut)
def resolve_alarm(
    alarm_id: int,
    payload: AlarmResolve | None = None,
    db: Session = Depends(get_db),
    # P0（1.0.13）：解决报警须有 alarm.close（operator 不可）。
    user: User = Depends(require_permission("alarm.close")),
):
    """解决报警。解决人取当前登录用户（与确认同一防伪造口径）；处理结果文本可选填。"""
    alarm = db.get(Alarm, alarm_id)
    if not alarm:
        raise HTTPException(status_code=404, detail="Alarm not found")
    alarm.status = "resolved"
    alarm.resolved_at = datetime.now(timezone.utc)
    alarm.resolved_by = user.id
    if payload is not None and payload.resolution is not None:
        alarm.resolution = payload.resolution
    db.commit()
    db.refresh(alarm)
    return alarm


# ---------- Alarm rules ----------
@router.get("/rules", response_model=list[AlarmRuleOut])
def list_rules(db: Session = Depends(get_db), device_id: Optional[int] = None):
    stmt = select(AlarmRule)
    if device_id:
        stmt = stmt.where(AlarmRule.device_id == device_id)
    return db.scalars(stmt).all()


@router.post("/rules", response_model=AlarmRuleOut, status_code=201)
def create_rule(payload: AlarmRuleCreate, db: Session = Depends(get_db),
                # P0（1.0.13）：新建/改报警限值须有 alarm.rule.write（仅 admin 角色与超管）。
                user: User = Depends(require_permission("alarm.rule.write"))):
    rule = AlarmRule(**payload.model_dump())
    db.add(rule)
    db.commit()
    db.refresh(rule)
    return rule


# ---------- 报警统计 ----------
@router.get("/stats", response_model=AlarmStatsOut)
def alarm_stats(
    limit: int = Query(10, ge=1, le=100, description="最常报警点位 Top-N"),
    db: Session = Depends(get_db),
):
    """最近 24h 每小时报警数（按小时分桶）与最常报警点位 Top-N（全时段）。
    status="suppressed" 的抖动抑制标记行不是真正开出的报警，不计入统计。"""
    now = datetime.now(timezone.utc)
    # 24 个整点桶，覆盖 [当前小时-23h, 当前小时]（含当前小时这个未走完的桶）
    end = now.replace(minute=0, second=0, microsecond=0)
    start = end - timedelta(hours=23)
    hour_counts: dict[datetime, int] = {}
    for a in db.scalars(
        select(Alarm).where(Alarm.triggered_at >= start, Alarm.status != "suppressed")
    ).all():
        t = a.triggered_at
        if t is None:
            continue
        if t.tzinfo is None:
            t = t.replace(tzinfo=timezone.utc)
        key = t.replace(minute=0, second=0, microsecond=0)
        hour_counts[key] = hour_counts.get(key, 0) + 1
    hourly = [
        {"hour": (start + timedelta(hours=i)).isoformat(),
         "count": hour_counts.get(start + timedelta(hours=i), 0)}
        for i in range(24)
    ]
    top_rows = db.execute(
        select(Alarm.device_id, Alarm.component_name, func.count().label("n"))
        .where(Alarm.status != "suppressed")
        .group_by(Alarm.device_id, Alarm.component_name)
        .order_by(func.count().desc())
        .limit(limit)
    ).all()
    top = [
        {"device_id": device_id, "component_name": component_name, "count": int(n)}
        for device_id, component_name, n in top_rows
    ]
    return {"hourly": hourly, "top_components": top}


# ---------- 报警屏蔽 ----------
def _aware(dt: Optional[datetime]) -> Optional[datetime]:
    if dt is None:
        return None
    return dt if dt.tzinfo else dt.replace(tzinfo=timezone.utc)


@router.get("/shelves", response_model=list[AlarmShelfOut])
def list_shelves(db: Session = Depends(get_db)):
    """只列未过期的屏蔽：过期屏蔽在查询时即视为自动恢复，不再列出。"""
    now = datetime.now(timezone.utc)
    rows = db.scalars(select(AlarmShelf).order_by(AlarmShelf.created_at.desc())).all()
    return [s for s in rows if s.expires_at is None or _aware(s.expires_at) > now]


@router.post("/shelves", response_model=AlarmShelfOut, status_code=201)
def create_shelf(payload: AlarmShelfCreate, db: Session = Depends(get_db), user: User = Depends(require_permission("alarm.rule.write"))):
    if payload.rule_id is None and not payload.component_name:
        raise HTTPException(status_code=422, detail="rule_id and component_name cannot both be empty")
    if payload.rule_id is not None and db.get(AlarmRule, payload.rule_id) is None:
        raise HTTPException(status_code=404, detail="Alarm rule not found")
    shelf = AlarmShelf(**payload.model_dump(), created_by=user.id)
    db.add(shelf)
    db.commit()
    db.refresh(shelf)
    return shelf


@router.delete("/shelves/{shelf_id}", status_code=204)
def delete_shelf(shelf_id: int, db: Session = Depends(get_db), user: User = Depends(require_permission("alarm.rule.write"))):
    shelf = db.get(AlarmShelf, shelf_id)
    if not shelf:
        raise HTTPException(status_code=404, detail="Alarm shelf not found")
    db.delete(shelf)
    db.commit()
    return None


# ---------- 检修窗口 ----------
@router.get("/maintenance-windows", response_model=list[MaintenanceWindowOut])
def list_maintenance_windows(db: Session = Depends(get_db)):
    return db.scalars(select(MaintenanceWindow).order_by(MaintenanceWindow.starts_at.desc())).all()


@router.post("/maintenance-windows", response_model=MaintenanceWindowOut, status_code=201)
def create_maintenance_window(
    payload: MaintenanceWindowCreate, db: Session = Depends(get_db), user: User = Depends(require_permission("alarm.rule.write"))
):
    if payload.device_id is None and not payload.component_name:
        raise HTTPException(status_code=422, detail="device_id and component_name cannot both be empty")
    if payload.device_id is not None and db.get(Device, payload.device_id) is None:
        raise HTTPException(status_code=404, detail="Device not found")
    if payload.ends_at <= payload.starts_at:
        raise HTTPException(status_code=422, detail="ends_at must be after starts_at")
    # 1.0.14 修复：旧接口与新接口 /maintenance/windows 同一套约束，否则同一张表
    # 能从旧接口建出"无理由、长达一年"的窗口（新接口要求 reason 必填、最长 7 天）。
    # 不加回溯校验：旧测试用 starts_at 早于现在 10 分钟的窗口，老行为保留。
    if not (payload.reason or "").strip() or len((payload.reason or "").strip()) < 2:
        raise HTTPException(status_code=422, detail="reason 必填：为什么要屏蔽（审计要用）")
    from app.models.maintenance_window import MAX_WINDOW_MINUTES

    if (payload.ends_at - payload.starts_at) > timedelta(minutes=MAX_WINDOW_MINUTES):
        raise HTTPException(status_code=422, detail="维护窗口最长 7 天；更长的检修请分段登记")
    window = MaintenanceWindow(**payload.model_dump(), created_by=user.id)
    db.add(window)
    db.commit()
    db.refresh(window)
    return window


@router.delete("/maintenance-windows/{window_id}", status_code=204)
def delete_maintenance_window(window_id: int, db: Session = Depends(get_db), user: User = Depends(require_permission("alarm.rule.write"))):
    window = db.get(MaintenanceWindow, window_id)
    if not window:
        raise HTTPException(status_code=404, detail="Maintenance window not found")
    db.delete(window)
    db.commit()
    return None


# ---------- 报警 -> AI诊断 / 全链路 ----------
@router.post("/{alarm_id}/diagnose", response_model=DiagnosisOut)
def diagnose_alarm(alarm_id: int, db: Session = Depends(get_db), user: User = Depends(require_permission("ai.run"))):
    """对这条报警(重新)做 AI 诊断: 取报警发生前 24h 的有效读数(剔除 bad 质量)、规则包、知识库、SOP、
    历史维修复盘校准; 结果绑定到报警, 并刷新该报警上尚未完成的工单。"""
    from app.services import diagnosis_flow
    from app.services.alarms_hooks import refresh_open_work_order

    alarm = db.get(Alarm, alarm_id)
    if not alarm:
        raise HTTPException(status_code=404, detail="Alarm not found")
    if not alarm.component_name:
        raise HTTPException(status_code=422, detail="Alarm has no component_name; nothing to diagnose")
    diagnosis = diagnosis_flow.diagnose_alarm(db, alarm, source="alarm_manual", user_id=user.id)
    refresh_open_work_order(db, alarm, diagnosis)
    db.commit()
    db.refresh(diagnosis)
    return diagnosis


@router.get("/{alarm_id}/chain")
def alarm_chain(alarm_id: int, db: Session = Depends(get_db)) -> dict:
    """这条报警的全链路视图: 设备→TAG→通讯→实时数据→数据质量→报警→AI诊断→知识库→工单→维修结果→AI反馈,
    每一环的当前状态 + 明确指出哪一环是断的(break_points)。"""
    from app.services.chain_trace import build_chain

    alarm = db.get(Alarm, alarm_id)
    if not alarm:
        raise HTTPException(status_code=404, detail="Alarm not found")
    return build_chain(db, alarm)
