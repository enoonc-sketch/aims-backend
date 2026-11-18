"""维护窗口（报警屏蔽）的查询逻辑。读数落在窗口内 => 质量记为 maintenance（见 data_quality）。

窗口有效区间 = [starts_at, min(ends_at, ended_at)) —— 提前结束（ended_at）立即生效，到期自动失效。
合并说明（1.0.14）：列名按 1.0.13 的 starts_at / ends_at（fix-3 的 start_time / end_time 已映射）。
"""
from __future__ import annotations

from dataclasses import dataclass, field
from datetime import datetime, timezone
from typing import Optional

from sqlalchemy import func, select
from sqlalchemy.orm import Session

from app.models.alarm import MaintenanceWindow  # 统一模型（1.0.13 位置）


def aware(dt: Optional[datetime]) -> Optional[datetime]:
    if dt is None:
        return None
    return dt if dt.tzinfo else dt.replace(tzinfo=timezone.utc)


def effective_end(w: MaintenanceWindow) -> datetime:
    end = aware(w.ends_at)
    ended = aware(w.ended_at)
    return min(end, ended) if ended is not None else end


def status_of(w: MaintenanceWindow, now: Optional[datetime] = None) -> str:
    """scheduled(未开始) / active(生效中) / ended(提前结束) / expired(已到期)"""
    now = now or datetime.now(timezone.utc)
    if now < aware(w.starts_at):
        return "scheduled" if w.ended_at is None else "ended"
    if now >= effective_end(w):
        return "ended" if w.ended_at is not None and aware(w.ended_at) < aware(w.ends_at) else "expired"
    return "active"


@dataclass
class WindowSet:
    windows: list[MaintenanceWindow] = field(default_factory=list)

    def match(self, component: Optional[str], ts: datetime) -> Optional[MaintenanceWindow]:
        ts = aware(ts)
        for w in self.windows:
            if w.component_name and w.component_name != component:
                continue
            if aware(w.starts_at) <= ts < effective_end(w):
                return w
        return None


def load_windows(db: Session, device_id: int, start: datetime, end: datetime) -> WindowSet:
    """取与 [start, end] 有交集的窗口（一次查询，供一批读数使用）。

    1.0.14 修复两处：
    - 预筛条件与 effective_end() 同口径：窗口生效到 min(ends_at, ended_at)，
      旧代码用 coalesce(ended_at, ends_at)——ended_at 晚于 ends_at 的脏数据
      会被预筛放行、再被 match() 拒掉，两处口径不一致。
    - 只按设备过滤会漏掉"只填点位不填设备"的窗口（1.0.13 的模型文档明确允许
      device_id 为空、只按 component_name 抑制全设备同名点位；alarm_suppression
      本来就认这种窗口，data_quality 却看不见它——同一窗口两边判定打架）。
      这里把设备为空且点位不为空的窗口也取回来，点位匹配仍由 match() 把关。
    - 排序固定（starts_at, id），重叠窗口的 window_id 归属不再看运气。
    """
    start, end = aware(start), aware(end)
    rows = db.scalars(
        select(MaintenanceWindow).where(
            (MaintenanceWindow.device_id == device_id)
            | ((MaintenanceWindow.device_id.is_(None)) & (MaintenanceWindow.component_name.is_not(None))),
            MaintenanceWindow.starts_at <= end,
            MaintenanceWindow.ends_at > start,
            (MaintenanceWindow.ended_at.is_(None)) | (MaintenanceWindow.ended_at > start),
        ).order_by(MaintenanceWindow.starts_at, MaintenanceWindow.id)
    ).all()
    return WindowSet(list(rows))


def active_window(db: Session, device_id: int, component: Optional[str], at: Optional[datetime] = None) -> Optional[MaintenanceWindow]:
    at = aware(at) or datetime.now(timezone.utc)
    return load_windows(db, device_id, at, at).match(component, at)
