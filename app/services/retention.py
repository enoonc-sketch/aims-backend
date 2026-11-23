"""数据保留 / 清理服务（AIMS 1.0 阶段 1，审计项 D-1）。

审计结论：`data_retention_days` 这个键在种子数据里写了 365 天，但全代码库
没有任何消费者——measurements / acquisition_events / audit_logs /
dashboard_snapshots / external_sync_logs / login_failures 全部无限增长，
时序表最终会拖垮整机磁盘。

本模块提供：
- `run_retention(db, now=None)` —— 按保留天数清理各表，返回每张表删除的行数。
  保留天数从 system_settings 读取（默认 365），key 见 RETENTION_KEYS。
- `recover_orphan_imports(db)` —— 把崩溃/中断后永久停留在 processing 的
  导入批次标记为 failed（审计项 D-2 的一半；另一半是 process_readings
  里的分批提交）。

由 external_scheduler 的每日任务（retention_daily）调用；也可通过
`python -m app.deploy.cli maintenance` 手工触发。
"""
from __future__ import annotations

import logging
import shutil
from datetime import datetime, timedelta, timezone
from pathlib import Path

from fastapi import HTTPException
from sqlalchemy import delete, func, select
from sqlalchemy.orm import Session

from app.models.analysis import DashboardSnapshot
from app.models.external_source import ExternalSyncLog
from app.models.industrial import AcquisitionEvent
from app.models.maintenance_window import GatewayIngestLog, MaintenanceWindow  # fix-3
from app.models.measurement import Measurement, MeasurementImport
from app.models.system import AuditLog, LoginFailure, SystemSetting

logger = logging.getLogger("aims.retention")

# key -> (说明, 默认天数)。新增可清理表时在这里登记即可。
RETENTION_KEYS: dict[str, tuple[str, int]] = {
    "data_retention_days": ("测量读数保留天数", 365),
    "audit_log_retention_days": ("审计日志保留天数", 730),
    "snapshot_retention_days": ("看板快照保留天数", 180),
    "sync_log_retention_days": ("外部同步日志保留天数", 180),
    "acquisition_event_retention_days": ("采集事件保留天数", 365),
    "login_failure_retention_days": ("登录失败记录保留天数", 30),
    "ingest_log_retention_days": ("网关入库记录保留天数", 30),  # fix-3
    "maintenance_window_retention_days": ("维护窗口记录保留天数", 730),  # fix-3
}

# 登录失败记录量小且自愈，单独用较短默认值


def get_retention_days(db: Session, key: str) -> int:
    desc, default = RETENTION_KEYS[key]
    row = db.scalar(select(SystemSetting).where(SystemSetting.key == key))
    if row is None or not row.value:
        return default
    try:
        days = int(row.value)
    except (TypeError, ValueError):
        return default
    return days if days > 0 else default


def _chunked_delete(db: Session, model, where_clause, *, chunk_rows: int = 5000) -> int:
    """分块执行 DELETE，避免一次性锁住大表/产生超大事务。

    每轮先 SELECT 一批主键，再按主键 IN 删除并提交（SQLite 与 PostgreSQL
    通用写法）。返回删除总行数。
    """
    pk = list(model.__table__.primary_key.columns)[0]
    total = 0
    for _round in range(100000):  # 硬上限防意外死循环
        ids = db.execute(select(pk).where(where_clause).limit(chunk_rows)).scalars().all()
        if not ids:
            break
        db.execute(delete(model).where(pk.in_(ids)))
        db.commit()
        total += len(ids)
    return total


def run_retention(db: Session, *, now: datetime | None = None) -> dict[str, int]:
    """按 system_settings 里的保留天数清理各表。返回 {key: deleted_rows}。"""
    now = now or datetime.now(timezone.utc)
    result: dict[str, int] = {}

    def cutoff(key: str) -> datetime:
        return now - timedelta(days=get_retention_days(db, key))

    # 测量读数（最大的表，最先清）
    c = cutoff("data_retention_days")
    result["data_retention_days"] = _chunked_delete(
        db, Measurement, Measurement.time < c
    )

    # 采集事件（工业域高频表）
    c = cutoff("acquisition_event_retention_days")
    result["acquisition_event_retention_days"] = _chunked_delete(
        db, AcquisitionEvent, AcquisitionEvent.event_time < c
    )

    # 审计日志
    c = cutoff("audit_log_retention_days")
    result["audit_log_retention_days"] = _chunked_delete(
        db, AuditLog, AuditLog.created_at < c
    )

    # 看板快照
    c = cutoff("snapshot_retention_days")
    result["snapshot_retention_days"] = _chunked_delete(
        db, DashboardSnapshot, DashboardSnapshot.snapshot_at < c
    )

    # 外部同步日志
    c = cutoff("sync_log_retention_days")
    result["sync_log_retention_days"] = _chunked_delete(
        db, ExternalSyncLog, ExternalSyncLog.started_at < c
    )

    # 登录失败记录（审计报告 L 项：模型注释承诺 purge 但从未实现）
    c = cutoff("login_failure_retention_days")
    result["login_failure_retention_days"] = _chunked_delete(
        db, LoginFailure, LoginFailure.created_at < c
    )

    # fix-3：网关入库记录（每次 /communication/ingest 一行，量小但会一直涨）
    c = cutoff("ingest_log_retention_days")
    result["ingest_log_retention_days"] = _chunked_delete(db, GatewayIngestLog, GatewayIngestLog.received_at < c)

    # fix-3：维护窗口（屏蔽记录有追溯价值，保留得久一些；只清已结束很久的）
    c = cutoff("maintenance_window_retention_days")
    result["maintenance_window_retention_days"] = _chunked_delete(db, MaintenanceWindow, MaintenanceWindow.ends_at < c)

    logger.info("Retention run: %s", {k: v for k, v in result.items() if v})
    return result


def recover_orphan_imports(db: Session, *, stale_minutes: int = 60) -> int:
    """把停留在 processing 超过 stale_minutes 的导入批次标记为 failed。

    导入端点先以 status=processing 提交批次，成功后才改成 done；进程在
    中间崩溃/被杀时批次会永远停留，数据页将显示一个虚假的"导入中"。
    """
    now = datetime.now(timezone.utc)
    threshold = now - timedelta(minutes=stale_minutes)
    orphans = db.scalars(
        select(MeasurementImport).where(
            MeasurementImport.status == "processing",
            MeasurementImport.created_at < threshold,
        )
    ).all()
    for row in orphans:
        row.status = "failed"
    if orphans:
        db.commit()
        logger.warning("Marked %d orphan import batch(es) as failed", len(orphans))
    return len(orphans)


# ---------------------------------------------------------------------------
# 磁盘熔断（安全报告 M-05）：网关 ingest 是最大写入源，批量写库前先查剩余
# 空间；不足 1 GiB 直接 429 拒绝，数据留在网关本地队列等下次重发，而不是
# 把盘写满拖死整机。external_scheduler 的每小时磁盘巡视（schedule_disk_watch）
# 用 2 GiB 阈值提前跑保留清理，两处阈值不要混：巡视是预警+清理，熔断是硬拒。
# ---------------------------------------------------------------------------
BULK_WRITE_MIN_FREE_BYTES = 1 * 1024 ** 3  # 1 GiB


def _data_dir() -> Path:
    """磁盘检查的落点：SQLite 库文件所在目录；非 SQLite 时退回当前目录。"""
    from app.core.config import settings

    url = settings.DATABASE_URL or ""
    if url.startswith("sqlite:///"):
        path = url[len("sqlite:///"):]
        if path and path != ":memory:":
            return Path(path).expanduser().resolve().parent
    return Path.cwd()


def disk_free_bytes(path: Path | None = None) -> int:
    """剩余可用字节数；查不到（路径不存在等）时返回极大值——熔断宁可漏拦
    一次也不能因探测失败把采集全打死（巡视任务仍会报警）。"""
    try:
        return shutil.disk_usage(str(path or _data_dir())).free
    except OSError:
        logger.warning("disk_usage probe failed for %s", path or _data_dir(), exc_info=True)
        return 1 << 62


def ensure_disk_room_for_bulk_write(min_free_bytes: int = BULK_WRITE_MIN_FREE_BYTES) -> None:
    """批量写入前磁盘熔断（M-05）：剩余空间不足 min_free_bytes 时抛 429。"""
    free = disk_free_bytes()
    if free < min_free_bytes:
        logger.error(
            "Bulk write refused: only %.2f GiB free (< %.2f GiB floor)",
            free / 1024 ** 3, min_free_bytes / 1024 ** 3,
        )
        raise HTTPException(
            status_code=429,
            detail="磁盘剩余空间不足，批量写入已熔断拒绝；请清理数据或扩容后重发",
        )


def _retention_targets():
    """(key, model, 时间列) 清理目标表，与 run_retention 一一对应。"""
    return [
        ("data_retention_days", Measurement, Measurement.time),
        ("acquisition_event_retention_days", AcquisitionEvent, AcquisitionEvent.event_time),
        ("audit_log_retention_days", AuditLog, AuditLog.created_at),
        ("snapshot_retention_days", DashboardSnapshot, DashboardSnapshot.snapshot_at),
        ("sync_log_retention_days", ExternalSyncLog, ExternalSyncLog.started_at),
        ("login_failure_retention_days", LoginFailure, LoginFailure.created_at),
        ("ingest_log_retention_days", GatewayIngestLog, GatewayIngestLog.received_at),
        ("maintenance_window_retention_days", MaintenanceWindow, MaintenanceWindow.ends_at),
    ]


def preview_retention(db: Session, *, overrides: dict[str, int] | None = None,
                      now: datetime | None = None) -> list[dict]:
    """只统计不删除：每张清理目标表在（拟修改的）保留天数下会删多少行。

    供 system 高级设置的保留清理预览用（POST /system/advanced/retention/preview）。
    overrides 里的天数优先于 system_settings 与默认值。
    """
    now = now or datetime.now(timezone.utc)
    overrides = overrides or {}
    items = []
    for key, model, ts_col in _retention_targets():
        days = overrides.get(key) or get_retention_days(db, key)
        cutoff = now - timedelta(days=days)
        count = db.scalar(select(func.count()).select_from(model).where(ts_col < cutoff)) or 0
        items.append({
            "key": key,
            "description": RETENTION_KEYS[key][0],
            "table": model.__tablename__,
            "retention_days": days,
            "rows_to_delete": int(count),
        })
    return items
