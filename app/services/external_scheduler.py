"""APScheduler wiring for ExternalDatabase.auto_refresh_enabled /
refresh_interval_minutes — the "自动下载/定时刷新" half of the external-data
module. The "手动刷新" half just calls
`app.services.external_sync_service.run_sync_for_database` directly from
the API endpoint.

Runs in-process (APScheduler BackgroundScheduler): it only fires while this
FastAPI server process is alive, which matches this backend's normal
single-instance deployment. Running multiple API replicas of this service
would double-schedule jobs unless this is moved to a dedicated worker
process reading the same `is_enabled`/`auto_refresh_enabled` config.
"""
from __future__ import annotations

import logging

from sqlalchemy import select

from app.db.session import get_session_factory
from app.models.external_source import ExternalDatabase

logger = logging.getLogger("aims.external_scheduler")

_scheduler = None  # type: ignore[var-annotated]


def _job_id(database_id: int) -> str:
    return f"external_sync_{database_id}"


def get_scheduler():
    global _scheduler
    if _scheduler is None:
        try:
            from apscheduler.schedulers.background import BackgroundScheduler
        except ImportError:
            logger.warning("APScheduler is not installed; external auto-refresh is disabled")
            return None
        _scheduler = BackgroundScheduler(timezone="UTC")
        _scheduler.start()
    return _scheduler


def _run_job(database_id: int) -> None:
    # 阶段 F：经 ReliableTaskRunner 执行并留痕（幂等键按刷新间隔分槽，
    # 同一时间槽重复触发只跑一次）；触发方式仍是 APScheduler。
    import time as _time

    from app.services.task_scheduler import run_with_record, slot_key

    interval = 1
    SessionLocal = get_session_factory()
    db = SessionLocal()
    try:
        database = db.get(ExternalDatabase, database_id)
        if database is not None and database.refresh_interval_minutes:
            interval = max(int(database.refresh_interval_minutes), 1)
    finally:
        db.close()
    run_with_record(
        "external_sync", _do_run_job,
        slot_key(f"external_sync_{database_id}", str(int(_time.time() // (interval * 60)))),
        parameters={"database_id": database_id},
    )


def _do_run_job(database_id: int) -> None:
    from app.services.external_sync_service import run_sync_for_database

    SessionLocal = get_session_factory()
    db = SessionLocal()
    try:
        database = db.get(ExternalDatabase, database_id)
        if database is None or not database.is_enabled or not database.auto_refresh_enabled:
            return
        run_sync_for_database(db, database, triggered_by="scheduled")
    finally:
        db.close()


def schedule_database(database: ExternalDatabase) -> None:
    """(Re)schedule the periodic job for one ExternalDatabase, or remove it
    if auto-refresh is off / not configured. Call this any time a
    database's config changes (create/update/delete), not just at startup."""
    try:
        from apscheduler.triggers.interval import IntervalTrigger
    except ImportError:
        logger.warning("APScheduler is not installed; external auto-refresh is disabled")
        return

    scheduler = get_scheduler()
    if scheduler is None:
        return
    job_id = _job_id(database.id)
    if scheduler.get_job(job_id):
        scheduler.remove_job(job_id)

    if not (database.is_enabled and database.auto_refresh_enabled and database.refresh_interval_minutes):
        return

    scheduler.add_job(
        _run_job,
        trigger=IntervalTrigger(minutes=database.refresh_interval_minutes),
        id=job_id,
        args=[database.id],
        replace_existing=True,
        max_instances=1,
        coalesce=True,
    )
    logger.info(
        "Scheduled external database %s every %s minute(s)", database.id, database.refresh_interval_minutes
    )


def unschedule_database(database_id: int) -> None:
    scheduler = get_scheduler()
    if scheduler is None:
        return
    job_id = _job_id(database_id)
    if scheduler.get_job(job_id):
        scheduler.remove_job(job_id)


def init_all_jobs() -> None:
    """Load every enabled auto-refresh database and schedule it. Call once
    on app startup (app/main.py lifespan)."""
    try:
        # Optional dependency: deployments that don't enable external auto-refresh
        # should still start cleanly without APScheduler installed.
        from apscheduler.triggers.interval import IntervalTrigger  # noqa: F401
    except ImportError:
        logger.warning("APScheduler is not installed; skipping external scheduler startup")
        return
    SessionLocal = get_session_factory()
    db = SessionLocal()
    try:
        databases = db.scalars(
            select(ExternalDatabase).where(
                ExternalDatabase.is_enabled.is_(True),
                ExternalDatabase.auto_refresh_enabled.is_(True),
            )
        ).all()
        for database in databases:
            schedule_database(database)
        logger.info("External data scheduler: %d auto-refresh job(s) loaded", len(databases))
    except Exception:
        logger.exception("Failed to load external data scheduler jobs")
    finally:
        db.close()


# ---------------------------------------------------------------------------
# 通讯中断自动巡检（AIMS 1.0 阶段 1，审计项 F-6）
#
# POST /communication/scan-stale 的逻辑以前从未被任何调度者调用——独立桌面
# 部署时通讯中断永远只有人工点按钮才会被发现。现在按固定间隔自动巡检，
# 与端点共用 app/services/data_health.scan_stale_tags 的同一实现。
# ---------------------------------------------------------------------------
COMM_STALE_SCAN_JOB_ID = "comm_stale_scan"


def schedule_comm_stale_scan(interval_minutes: int = 5, stale_minutes: int = 15) -> None:
    """Register (or replace) the periodic comm-stale scan job. Call once on
    app startup alongside init_all_jobs()."""
    scheduler = get_scheduler()
    if scheduler is None:
        return
    if scheduler.get_job(COMM_STALE_SCAN_JOB_ID):
        scheduler.remove_job(COMM_STALE_SCAN_JOB_ID)
    from apscheduler.triggers.interval import IntervalTrigger

    scheduler.add_job(
        _run_comm_stale_scan,
        trigger=IntervalTrigger(minutes=interval_minutes),
        id=COMM_STALE_SCAN_JOB_ID,
        args=[stale_minutes],
        replace_existing=True,
        max_instances=1,
        coalesce=True,
    )
    logger.info("Scheduled comm-stale scan every %d minute(s)", interval_minutes)


def _run_comm_stale_scan(stale_minutes: int) -> None:
    import time as _time

    from app.services.task_scheduler import run_with_record, slot_key

    run_with_record(
        "comm_stale_scan", _do_comm_stale_scan,
        slot_key("comm_stale_scan", str(int(_time.time() // 300))),
        parameters={"stale_minutes": stale_minutes},
    )


def _do_comm_stale_scan(stale_minutes: int) -> None:
    from app.services.data_health import scan_stale_tags

    SessionLocal = get_session_factory()
    db = SessionLocal()
    try:
        out = scan_stale_tags(db, stale_minutes)
        if out.comm_alarms_created:
            logger.warning("Comm-stale scan: %d new comm alarm(s)", out.comm_alarms_created)
    finally:
        db.close()


# ---------------------------------------------------------------------------
# 数据保留清理任务（AIMS 1.0 阶段 1，审计项 D-1）
#
# measurements / audit_logs 等表以前无限增长（data_retention_days 键没有任何
# 消费者）。现在每日凌晨 03:00 自动按 system_settings 里的保留天数清理。
# ---------------------------------------------------------------------------
RETENTION_JOB_ID = "retention_daily"


def schedule_retention(hour: int = 3) -> None:
    """Register the daily retention job (default 03:00 UTC). Call once on app
    startup. Also runs one sweep at startup so long-idle machines catch up."""
    scheduler = get_scheduler()
    if scheduler is None:
        return
    if scheduler.get_job(RETENTION_JOB_ID):
        scheduler.remove_job(RETENTION_JOB_ID)
    from apscheduler.triggers.cron import CronTrigger

    scheduler.add_job(
        _run_retention,
        trigger=CronTrigger(hour=hour, minute=30),
        id=RETENTION_JOB_ID,
        replace_existing=True,
        max_instances=1,
        coalesce=True,
    )
    logger.info("Scheduled daily retention job at %02d:30 UTC", hour)


def _run_retention() -> None:
    from datetime import datetime, timezone

    from app.services.task_scheduler import run_with_record, slot_key

    run_with_record(
        "retention_daily", _do_retention,
        slot_key("retention_daily", datetime.now(timezone.utc).strftime("%Y%m%d")),
    )


def _do_retention() -> None:
    from app.services.retention import run_retention

    SessionLocal = get_session_factory()
    db = SessionLocal()
    try:
        run_retention(db)
    finally:
        db.close()


# ---------------------------------------------------------------------------
# 标定到期提醒（AIMS 1.0.13 P2）
#
# 每天扫描 devices.next_due 在 `days` 天内到期的设备并记一条系统日志
# （已有提醒机制只有 notifications 表且必须绑定 user_id，定时任务没有
# “提醒谁”的上下文，所以不发明新通知通道；到期清单由 GET /calibration/due
# 暴露，前端标定页直接展示）。
# ---------------------------------------------------------------------------
CALIBRATION_DUE_JOB_ID = "calibration_due_daily"


def scan_calibration_due(db, days: int = 7) -> list[dict]:
    """Devices due for calibration within `days` (overdue included), earliest
    due date first. Logs one warning line per due device so the daily run
    leaves a trace in the system log. Pure query + logging: safe to call
    from tests without a scheduler."""
    from datetime import date, timedelta

    from app.models.device import Device

    today = date.today()
    horizon = today + timedelta(days=days)
    rows = db.scalars(
        select(Device)
        .where(Device.next_due.is_not(None), Device.next_due <= horizon)
        .order_by(Device.next_due.asc(), Device.id.asc())
    ).all()
    out = []
    for d in rows:
        days_left = (d.next_due - today).days
        item = {
            "device_id": d.id,
            "device_code": d.device_code,
            "device_name": d.name,
            "next_due": d.next_due,
            "days_left": days_left,
            "overdue": days_left < 0,
        }
        out.append(item)
        logger.warning(
            "Calibration due: device %s (%s) next_due=%s (%d day(s) left)",
            d.device_code, d.name, d.next_due, days_left,
        )
    return out


def schedule_calibration_due(hour: int = 8) -> None:
    """Register the daily calibration-due scan (default 08:00 UTC). Call once
    on app startup alongside schedule_retention()."""
    scheduler = get_scheduler()
    if scheduler is None:
        return
    if scheduler.get_job(CALIBRATION_DUE_JOB_ID):
        scheduler.remove_job(CALIBRATION_DUE_JOB_ID)
    from apscheduler.triggers.cron import CronTrigger

    scheduler.add_job(
        _run_calibration_due,
        trigger=CronTrigger(hour=hour, minute=0),
        id=CALIBRATION_DUE_JOB_ID,
        replace_existing=True,
        max_instances=1,
        coalesce=True,
    )
    logger.info("Scheduled daily calibration-due scan at %02d:00 UTC", hour)


def _run_calibration_due() -> None:
    from datetime import datetime, timezone

    from app.services.task_scheduler import run_with_record, slot_key

    run_with_record(
        "calibration_due_daily", _do_calibration_due,
        slot_key("calibration_due_daily", datetime.now(timezone.utc).strftime("%Y%m%d")),
    )


def _do_calibration_due() -> None:
    SessionLocal = get_session_factory()
    db = SessionLocal()
    try:
        due = scan_calibration_due(db)
        if due:
            logger.warning("Calibration-due scan: %d device(s) due within 7 days", len(due))
    finally:
        db.close()


# ---------------------------------------------------------------------------
# 磁盘巡视（安全报告 M-05）：每小时看一眼数据盘剩余空间，低于 2 GiB 立即
# 跑一轮保留清理，不等每日 03:30 的定时清理。ingest 端的 1 GiB 硬熔断
# （retention.ensure_disk_room_for_bulk_write）是最后一道闸，巡视是提前量。
# ---------------------------------------------------------------------------
DISK_WATCH_JOB_ID = "disk_watch_hourly"
DISK_WATCH_MIN_FREE_BYTES = 2 * 1024 ** 3  # 2 GiB


def schedule_disk_watch(interval_hours: int = 1,
                        min_free_bytes: int = DISK_WATCH_MIN_FREE_BYTES) -> None:
    """Register (or replace) the hourly disk-watch job. Call once on app
    startup alongside schedule_retention()."""
    scheduler = get_scheduler()
    if scheduler is None:
        return
    if scheduler.get_job(DISK_WATCH_JOB_ID):
        scheduler.remove_job(DISK_WATCH_JOB_ID)
    from apscheduler.triggers.interval import IntervalTrigger

    scheduler.add_job(
        _run_disk_watch,
        trigger=IntervalTrigger(hours=interval_hours),
        id=DISK_WATCH_JOB_ID,
        args=[min_free_bytes],
        replace_existing=True,
        max_instances=1,
        coalesce=True,
    )
    logger.info("Scheduled disk watch every %d hour(s) (floor %.1f GiB)",
                interval_hours, min_free_bytes / 1024 ** 3)


def _run_disk_watch(min_free_bytes: int = DISK_WATCH_MIN_FREE_BYTES) -> None:
    import time as _time

    from app.services.task_scheduler import run_with_record, slot_key

    run_with_record(
        "disk_watch_hourly", _do_disk_watch,
        slot_key("disk_watch_hourly", str(int(_time.time() // 3600))),
        parameters={"min_free_bytes": min_free_bytes},
    )


# ---------------------------------------------------------------------------
# ingest 本地缓冲重放（阶段 F）：主库写入失败时转入 ingest_spool 的批次，
# 每分钟尝试重放一次（upsert 幂等）；无缓冲时是空转。
# ---------------------------------------------------------------------------
SPOOL_REPLAY_JOB_ID = "ingest_spool_replay"


def schedule_spool_replay(interval_minutes: int = 1) -> None:
    """Register (or replace) the ingest-spool replay job. Call once on startup."""
    scheduler = get_scheduler()
    if scheduler is None:
        return
    if scheduler.get_job(SPOOL_REPLAY_JOB_ID):
        scheduler.remove_job(SPOOL_REPLAY_JOB_ID)
    from apscheduler.triggers.interval import IntervalTrigger

    scheduler.add_job(
        _run_spool_replay,
        trigger=IntervalTrigger(minutes=interval_minutes),
        id=SPOOL_REPLAY_JOB_ID,
        replace_existing=True,
        max_instances=1,
        coalesce=True,
    )
    logger.info("Scheduled ingest spool replay every %d minute(s)", interval_minutes)


def _run_spool_replay() -> None:
    import time as _time

    from app.services.task_scheduler import run_with_record, slot_key

    run_with_record(
        "ingest_spool_replay", _do_spool_replay,
        slot_key("ingest_spool_replay", str(int(_time.time() // 60))),
    )


def _do_spool_replay() -> None:
    from app.services.ingest_spool import replay_spool

    replay_spool()


def _do_disk_watch(min_free_bytes: int = DISK_WATCH_MIN_FREE_BYTES) -> None:
    from app.services.retention import disk_free_bytes, run_retention

    free = disk_free_bytes()
    if free >= min_free_bytes:
        return
    logger.warning(
        "Disk watch: only %.2f GiB free (< %.2f GiB floor); running retention now",
        free / 1024 ** 3, min_free_bytes / 1024 ** 3,
    )
    SessionLocal = get_session_factory()
    db = SessionLocal()
    try:
        run_retention(db)
    finally:
        db.close()
