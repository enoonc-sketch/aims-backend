"""服务端 ingest 本地缓冲队列（阶段 F，数据链加固）。

网关推送是最大写入源。主库写入失败（断连/锁/磁盘瞬时错误）时，批次不能
静默丢弃：落库失败的读数写入本机独立 SQLite 缓冲文件（数据目录下
ingest_spool.db），主库恢复后由 replay_spool() 重放。

重放幂等性：重放走 data_chain.process_readings，其写入是按主键
(time, device_id, component_name) 的 ON CONFLICT DO UPDATE upsert，
同一批重放多次不会产生重复行。重放按历史回填语义（realtime=False）：
不因旧数据把设备置在线、不关通讯中断报警。

缓冲文件独立于主库（主库是 PG 时也一样落本地文件），进程崩溃不丢。
路径可用环境变量 AIMS_INGEST_SPOOL_PATH 覆盖（测试用）。
"""
from __future__ import annotations

import json
import logging
import os
import sqlite3
from datetime import datetime, timezone
from pathlib import Path
from typing import Optional

logger = logging.getLogger("aims.ingest_spool")

_TABLE_SQL = """
CREATE TABLE IF NOT EXISTS spool_batches (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    gateway_code TEXT NOT NULL,
    rows_json TEXT NOT NULL,
    backfill INTEGER NOT NULL DEFAULT 0,
    created_at TEXT NOT NULL,
    attempts INTEGER NOT NULL DEFAULT 0,
    last_error TEXT
)
"""


def spool_path() -> Path:
    override = os.environ.get("AIMS_INGEST_SPOOL_PATH")
    if override:
        return Path(override).expanduser()
    from app.services.retention import _data_dir

    return _data_dir() / "ingest_spool.db"


def _connect() -> sqlite3.Connection:
    path = spool_path()
    path.parent.mkdir(parents=True, exist_ok=True)
    conn = sqlite3.connect(str(path), timeout=10)
    conn.execute("PRAGMA journal_mode=WAL")
    conn.execute(_TABLE_SQL)
    return conn


def _serialize_row(row) -> dict:
    ts = row.time
    return {
        "device_id": row.device_id,
        "component_name": row.component_name,
        "time": ts.isoformat() if isinstance(ts, datetime) else ts,
        "value": row.value,
        "quality": row.quality,
    }


def spool_rows(gateway_code: str, rows: list, backfill: bool = False) -> int:
    """把一批已映射的读数写入本地缓冲，返回缓冲行数。缓冲本身失败则抛错
    （调用方应把原始 DB 错误继续上抛，不能假装已接收）。"""
    if not rows:
        return 0
    payload = json.dumps([_serialize_row(r) for r in rows], ensure_ascii=False)
    conn = _connect()
    try:
        conn.execute(
            "INSERT INTO spool_batches (gateway_code, rows_json, backfill, created_at) VALUES (?, ?, ?, ?)",
            (gateway_code, payload, 1 if backfill else 0,
             datetime.now(timezone.utc).isoformat()),
        )
        conn.commit()
    finally:
        conn.close()
    logger.warning("ingest 落库失败，%d 条读数已转入本地缓冲 (gateway=%s)", len(rows), gateway_code)
    return len(rows)


def pending_count() -> int:
    """缓冲中待重放的批次数（缓冲文件不存在时为 0）。"""
    if not spool_path().exists():
        return 0
    conn = _connect()
    try:
        return int(conn.execute("SELECT COUNT(*) FROM spool_batches").fetchone()[0])
    finally:
        conn.close()


def _parse_time(value) -> Optional[datetime]:
    if value is None:
        return None
    if isinstance(value, datetime):
        return value
    try:
        return datetime.fromisoformat(str(value))
    except ValueError:
        return None


def replay_spool(db_factory=None, limit: int = 50) -> dict:
    """重放缓冲批次：逐批走 data_chain.process_readings（upsert 幂等），
    成功后删除缓冲行；失败保留并记 attempts/last_error，下轮再试。
    返回 {replayed_batches, replayed_rows, failed_batches, remaining}。"""
    result = {"replayed_batches": 0, "replayed_rows": 0, "failed_batches": 0, "remaining": 0}
    if not spool_path().exists():
        return result
    if db_factory is None:
        from app.db.session import get_session_factory

        db_factory = get_session_factory()

    conn = _connect()
    try:
        batches = conn.execute(
            "SELECT id, gateway_code, rows_json FROM spool_batches ORDER BY id LIMIT ?",
            (int(limit),),
        ).fetchall()
    finally:
        conn.close()
    if not batches:
        return result

    from app.models.device import Device
    from app.models.measurement import Measurement
    from app.services import data_chain

    for batch_id, gateway_code, rows_json in batches:
        try:
            raw_rows = json.loads(rows_json)
            by_device: dict[int, list] = {}
            for r in raw_rows:
                by_device.setdefault(int(r["device_id"]), []).append(Measurement(
                    time=_parse_time(r.get("time")),
                    device_id=int(r["device_id"]),
                    component_name=r.get("component_name"),
                    value=r.get("value"),
                    quality=r.get("quality"),
                ))
            db = db_factory()
            try:
                for dev_id, rows in by_device.items():
                    device = db.get(Device, dev_id)
                    if device is None:
                        logger.warning("缓冲重放：设备 %s 已不存在，跳过 %d 条", dev_id, len(rows))
                        continue
                    data_chain.process_readings(db, device, rows, realtime=False)
                db.commit()
            finally:
                db.close()
        except Exception as exc:  # noqa: BLE001
            result["failed_batches"] += 1
            logger.exception("缓冲重放失败 batch=%s gateway=%s", batch_id, gateway_code)
            conn = _connect()
            try:
                conn.execute(
                    "UPDATE spool_batches SET attempts = attempts + 1, last_error = ? WHERE id = ?",
                    (str(exc)[:500], batch_id),
                )
                conn.commit()
            finally:
                conn.close()
            continue
        conn = _connect()
        try:
            conn.execute("DELETE FROM spool_batches WHERE id = ?", (batch_id,))
            conn.commit()
        finally:
            conn.close()
        result["replayed_batches"] += 1
        result["replayed_rows"] += len(raw_rows)
    result["remaining"] = pending_count()
    if result["replayed_batches"]:
        logger.info("缓冲重放完成：%d 批 %d 条，剩余 %d 批",
                    result["replayed_batches"], result["replayed_rows"], result["remaining"])
    return result
