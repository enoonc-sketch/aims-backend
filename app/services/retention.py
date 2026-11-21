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
from sqlalchemy import delete, select
from sqlalchemy.orm import Session

from app.models.analysis import DashboardSnapshot
from app.models.external_source import ExternalSyncLog
from app.models.industrial import AcquisitionEvent, DataQualityEvent
from app.models.maintenance_window import GatewayIngestLog, MaintenanceWindow  # fix-3
from app.models.measurement import Measurement, MeasurementImport
from app.models.system import AuditLog, LoginFailure, SystemSetting

logger = logging.getLogger("aims.retention")

# 安全报告 M-05：批量写入的磁盘熔断与保留清理的水位触发。
# 批量写入（网关推送 / 批量接口 / 文件导入）是磁盘写满的最快路径：单条
# 实时写入体量小、保留不动；批量写入在剩余空间低于 1 GiB 时直接 429，
# 避免把 SQLite/Postgres 顶到“磁盘已满”后整个库不可用。
BULK_WRITE_MIN_FREE_BYTES = 1 * 1024 ** 3
# 保留清理的水位触发线：剩余空间低于 2 GiB 时，磁盘巡视任务不等每日
# 03:30，立即跑一次保留清理（只按既有保留天数删，不越权多删）。
RETENTION_DISK_TRIGGER_BYTES = 2 * 1024 ** 3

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


def disk_free_bytes(path: str | Path | None = None) -> int:
    """数据卷剩余字节数。默认检查数据目录所在的卷（数据库、日志、备份、
    模型都在同一卷上，任一路径的剩余空间都代表该卷）。路径不存在时沿
    父目录向上找；查不到则返回 -1（调用方按“未知”处理，不因此拦截写入）。"""
    try:
        from app.deploy.paths import load_layout

        target = Path(path) if path is not None else load_layout().data_dir
        while not target.exists():
            if target.parent == target:
                break
            target = target.parent
        return shutil.disk_usage(str(target)).free
    except Exception:  # noqa: BLE001 - 磁盘检查失败不能反过来堵住写入
        logger.warning("disk-space check failed", exc_info=True)
        return -1


def ensure_disk_room_for_bulk_write() -> None:
    """批量写入前的磁盘熔断（M-05）。剩余空间低于 1 GiB 时 429 拒绝，
    单条实时写入不受影响。检查本身失败时放行并记一条告警日志——熔断器
    坏了不能反过来让正常采集停摆。"""
    free = disk_free_bytes()
    if 0 <= free < BULK_WRITE_MIN_FREE_BYTES:
        logger.warning(
            "bulk write refused: only %d bytes free on the data volume", free
        )
        raise HTTPException(
            status_code=429,
            detail=(
                "磁盘剩余空间不足 1 GB，批量写入已暂停以保护数据库；"
                "请清理磁盘或等待保留清理任务执行，单条实时写入不受影响。"
            ),
        )


def run_retention_if_disk_low(db: Session) -> bool:
    """磁盘水位触发的保留清理（M-05）。剩余空间低于 2 GiB 时立即按既有
    保留天数跑一次清理，返回 True；空间充足时什么都不做，返回 False。
    由每小时一次的磁盘巡视任务调用，不等每日 03:30。"""
    free = disk_free_bytes()
    if 0 <= free < RETENTION_DISK_TRIGGER_BYTES:
        logger.warning(
            "disk low (%d bytes free): running retention early", free
        )
        run_retention(db)
        return True
    return False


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

    # 稳定性 S-05a：数据质量事件以前从不清理——它是按读数逐条记的，
    # 量级与 measurements 相当，却不在任何保留策略里。按与读数同一
    # 保留天数、同一截止点清理（measurement_time 字段）。
    result["data_quality_events"] = _chunked_delete(
        db, DataQualityEvent, DataQualityEvent.measurement_time < c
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


def _targets():
    """(结果键, 模型, 时间列, 保留天数键) —— 与 run_retention 的清理范围一一对应。"""
    return [
        ("data_retention_days", Measurement, Measurement.time, "data_retention_days"),
        ("data_quality_events", DataQualityEvent, DataQualityEvent.measurement_time, "data_retention_days"),
        ("acquisition_event_retention_days", AcquisitionEvent, AcquisitionEvent.event_time,
         "acquisition_event_retention_days"),
        ("audit_log_retention_days", AuditLog, AuditLog.created_at, "audit_log_retention_days"),
        ("snapshot_retention_days", DashboardSnapshot, DashboardSnapshot.snapshot_at, "snapshot_retention_days"),
        ("sync_log_retention_days", ExternalSyncLog, ExternalSyncLog.started_at, "sync_log_retention_days"),
        ("login_failure_retention_days", LoginFailure, LoginFailure.created_at, "login_failure_retention_days"),
        ("ingest_log_retention_days", GatewayIngestLog, GatewayIngestLog.received_at, "ingest_log_retention_days"),
        ("maintenance_window_retention_days", MaintenanceWindow, MaintenanceWindow.ends_at,
         "maintenance_window_retention_days"),
    ]


def preview_retention(db: Session, *, now: datetime | None = None,
                      overrides: dict[str, int] | None = None) -> list[dict]:
    """只统计、不删除：按当前（或 overrides 里拟改成的）保留天数，各表会被清理多少行。
    高级设置页"预览清理"用；让管理员在把保留期改短之前先看到后果。"""
    from sqlalchemy import func as _f

    now = now or datetime.now(timezone.utc)
    overrides = overrides or {}
    out = []
    for name, model, col, key in _targets():
        days = int(overrides.get(key) or get_retention_days(db, key))
        cut = now - timedelta(days=days)
        n = db.scalar(select(_f.count()).select_from(model).where(col < cut)) or 0
        total = db.scalar(select(_f.count()).select_from(model)) or 0
        out.append({"target": name, "table": model.__tablename__, "setting": key, "days": days,
                    "cutoff": cut.isoformat(), "rows_to_delete": int(n), "rows_total": int(total)})
    return out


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
