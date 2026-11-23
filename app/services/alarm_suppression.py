"""报警抑制判定（1.0.13 P1）：屏蔽（alarm_shelves）+ 检修窗口（maintenance_windows）。

判定前由 data_chain._evaluate_component 调用：未到期屏蔽、检修窗口内均不新开报警，
但抑制不是静默丢——调用方把返回的原因记进 ChainOutcome.suppressed（计数 + 日志），
前端/接口可据此看到「被抑制了几条、为什么」。
"""
from __future__ import annotations

from datetime import datetime, timezone
from typing import Optional

from sqlalchemy import select
from sqlalchemy.orm import Session

from app.models.alarm import AlarmRule, AlarmShelf, MaintenanceWindow
from app.models.device import Device


def _aware(dt: Optional[datetime]) -> Optional[datetime]:
    if dt is None:
        return None
    return dt if dt.tzinfo else dt.replace(tzinfo=timezone.utc)


def active_shelf(
    db: Session, *, rule: AlarmRule, component_name: str, now: Optional[datetime] = None,
) -> Optional[AlarmShelf]:
    """命中该规则或该点位、且未过期的屏蔽。expires_at 为空 = 不过期。"""
    now = _aware(now) or datetime.now(timezone.utc)
    for shelf in db.scalars(select(AlarmShelf)).all():
        if shelf.expires_at is not None and _aware(shelf.expires_at) <= now:
            continue
        if shelf.rule_id is not None and rule is not None and shelf.rule_id == rule.id:
            return shelf
        if shelf.component_name and shelf.component_name == component_name:
            return shelf
    return None


def active_maintenance_window(
    db: Session, *, device: Device, component_name: str, now: Optional[datetime] = None,
) -> Optional[MaintenanceWindow]:
    """覆盖此刻、命中该设备（与点位，若填了）的检修窗口。"""
    now = _aware(now) or datetime.now(timezone.utc)
    for w in db.scalars(select(MaintenanceWindow)).all():
        # 1.0.14：提前结束（ended_at，fix-3 的列）立即生效——只看 ends_at 会让已提前结束的
        # 窗口继续抑制报警（test_after_early_end_alarms_work_again 失败的根因）。
        effective_end = _aware(w.ends_at)
        if getattr(w, "ended_at", None) is not None:
            effective_end = min(effective_end, _aware(w.ended_at))
        if not (_aware(w.starts_at) <= now <= effective_end):
            continue
        if w.device_id is not None and w.device_id != device.id:
            continue
        if w.component_name and w.component_name != component_name:
            continue
        if w.device_id is None and not w.component_name:
            continue
        return w
    return None


def check_suppression(
    db: Session, *, device: Device, component_name: str, rule: AlarmRule,
    now: Optional[datetime] = None,
) -> Optional[str]:
    """返回抑制原因（未被抑制返回 None）。屏蔽优先于检修窗口。"""
    shelf = active_shelf(db, rule=rule, component_name=component_name, now=now)
    if shelf is not None:
        return f"屏蔽中（#{shelf.id}，{shelf.reason or '未注明原因'}）"
    window = active_maintenance_window(db, device=device, component_name=component_name, now=now)
    if window is not None:
        return f"检修窗口内（#{window.id}，{window.reason or '未注明原因'}）"
    return None
