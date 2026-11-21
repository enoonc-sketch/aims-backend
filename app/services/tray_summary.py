"""托盘用的报警摘要：未处理数、其中严重数、最新几条、历史最大 id。

max_id 取全部报警（含已确认 / 已解决）的最大 id，托盘靠它判断“有没有新报警”——
这样把报警处理掉不会让它倒退，也不会把旧报警当新报警再弹一次。
"""
from __future__ import annotations

from sqlalchemy import func, select
from sqlalchemy.orm import Session

from app.models.alarm import Alarm
from app.models.device import Device

MAX_MESSAGE_CHARS = 120


def alarm_summary(db: Session, limit: int = 5) -> dict:
    active_q = Alarm.status == "active"
    active = db.scalar(select(func.count()).select_from(Alarm).where(active_q)) or 0
    critical = db.scalar(select(func.count()).select_from(Alarm).where(active_q, Alarm.severity == "critical")) or 0
    max_id = db.scalar(select(func.max(Alarm.id))) or 0
    # 补丁 1.0.14-p1：托盘列出最近报警并可点开对应设备，所以带上设备编号/名称、组分与触发时间。
    # 原有字段（id / severity / message）不变；outer join：设备被删了报警仍显示。
    rows = db.execute(
        select(Alarm.id, Alarm.severity, Alarm.message, Alarm.device_id, Alarm.component_name,
               Alarm.triggered_at, Device.device_code, Device.name)
        .join(Device, Device.id == Alarm.device_id, isouter=True)
        .where(active_q).order_by(Alarm.id.desc()).limit(limit)).all()
    return {
        "active": int(active), "critical": int(critical), "max_id": int(max_id),
        "latest": [{
            "id": r.id, "severity": r.severity, "message": (r.message or "")[:MAX_MESSAGE_CHARS],
            "device_id": r.device_id, "device_code": r.device_code, "device_name": r.name,
            "component": r.component_name,
            "triggered_at": r.triggered_at.isoformat() if r.triggered_at else None,
        } for r in rows],
    }
