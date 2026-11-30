"""Measurements API — ingest and query time-series analyzer data (TimescaleDB)."""
import io
import logging
from datetime import datetime, timedelta, timezone
from typing import Optional

from fastapi import APIRouter, Depends, File, Form, HTTPException, Query, Response, UploadFile
from sqlalchemy import delete, func, select
from sqlalchemy.exc import IntegrityError
from sqlalchemy.orm import Session

from app.api.deps import get_current_user, get_db, require_permission
from app.models.device import Device
from app.models.external_source import ExternalDatabase
from app.models.measurement import Measurement, MeasurementImport
from app.models.system import User
from app.schemas.measurement import (
    HistoryPage,
    HistoryRow,
    ImportBatchOut,
    ImportResult,
    MeasurementBatchIn,
    MeasurementIn,
    MeasurementOut,
    TrendPoint,
    TrendSeries,
)
from app.services import data_chain, data_quality
from app.services.reading import Reading
from app.services.upload_security import check_dataframe, csv_row_cap, read_upload

router = APIRouter(prefix="/measurements", tags=["Measurements"])
logger = logging.getLogger("aims.measurements")

_MAX_IMPORT_BYTES = 20 * 1024 * 1024  # 20 MB
_TIME_COLUMN_CANDIDATES = ("time", "timestamp", "date", "datetime", "time(s)", "时间", "采集时间", "日期")
_COMPONENT_COLUMN_CANDIDATES = ("component", "component_name", "tag", "组分", "参数", "测点")
_VALUE_COLUMN_CANDIDATES = ("value", "reading", "数值", "读数", "测量值")

# Look-back window bound for /measurements and /measurements/trend. 720h (30 days) was
# too tight for legitimate historical queries (e.g. reviewing a year of imported data)
# and made the endpoint reject a plain "last N days" request from callers who import
# months of backfilled data at once. `limit` is what actually bounds result size, so
# the time window itself just needs a generous sanity cap rather than a tight one.
_MAX_LOOKBACK_HOURS = 24 * 3650  # ~10 years


def _chain_summary(out: data_chain.ChainOutcome) -> dict:
    return {
        "quality": out.quality,
        "alarms_created": len(out.alarms),
        "data_quality_alarms_created": len(out.dq_alarms),
        "alarms_suppressed": len(out.suppressed),
        "work_orders_created": len(out.work_orders),
    }


@router.post("", response_model=MeasurementOut, status_code=201, dependencies=[Depends(require_permission("measurement.write"))])
def ingest_measurement(payload: MeasurementIn, db: Session = Depends(get_db), user: User = Depends(get_current_user)):
    device = db.get(Device, payload.device_id)
    if not device:
        raise HTTPException(status_code=404, detail="Device not found")
    row = Measurement(
        time=payload.time or datetime.now(timezone.utc),
        device_id=payload.device_id,
        component_name=payload.component_name,
        value=payload.value,
        quality=payload.quality,
    )
    # 数据质量评估 -> 写库 -> TAG -> 报警 -> AI诊断 -> 知识库 -> 工单 (row.quality 会被就地定级)
    # 1.0.14 修复：realtime 按读数的新鲜程度定（与 /communication/ingest 同口径：
    # 最新读数在 15 分钟"实时窗口"内就是实时数据），不按"有没有带时间戳"定——
    # 旧代码里带了当前时间戳的实时读数会被当成补传，通讯中断报警永远不自动关闭。
    _ts = payload.time
    realtime = _ts is None or _ts >= datetime.now(timezone.utc) - timedelta(
        minutes=__import__("app.services.settings_registry", fromlist=["runtime"]).runtime("ingest.live_window_minutes"))
    dq = data_quality.validate_batch_readings(db, device, [row], realtime=realtime, deduplicate=True)
    if dq.blocked:
        raise HTTPException(status_code=422, detail={"message": "Measurement rejected by quality gate", "quality_stats": dq.stats()})
    data_chain.process_readings(db, device, dq.accepted, realtime=realtime)
    db.commit()
    out = MeasurementOut.model_validate(row).model_dump()
    out["quality_stats"] = dq.stats()
    return out


@router.post("/batch", status_code=201, dependencies=[Depends(require_permission("measurement.write"))])
def ingest_batch(payload: MeasurementBatchIn, db: Session = Depends(get_db), user: User = Depends(get_current_user)):
    """Bulk-insert readings for a device, e.g. from a CSV/Excel import (Data page)."""
    # 安全报告 M-05：批量写入的磁盘熔断（见 retention.ensure_disk_room_for_bulk_write）。
    from app.services.retention import ensure_disk_room_for_bulk_write

    ensure_disk_room_for_bulk_write()
    device = db.get(Device, payload.device_id)
    if not device:
        raise HTTPException(status_code=404, detail="Device not found")
    rows = [
        Measurement(
            time=r.time or datetime.now(timezone.utc),
            device_id=payload.device_id,
            component_name=r.component_name,
            value=r.value,
            quality=r.quality,
        )
        for r in payload.readings
    ]
    dq = data_quality.validate_batch_readings(db, device, rows, realtime=False, deduplicate=False)
    # deduplicate=False：批量导入走写入层的幂等 upsert（重导是为了修正值），已入库的
    # (设备, 组分, 时间) 应更新为新值而不是被拦截；质量门（缺失/非法值/未来时间戳）仍生效。
    out = data_chain.process_readings(db, device, dq.accepted, realtime=False) if dq.accepted else None
    db.commit()
    return {
        "inserted": len(dq.accepted),
        "quality_stats": dq.stats(),
        **(_chain_summary(out) if out is not None else {"quality": dq.report.summary(), "alarms_created": 0, "data_quality_alarms_created": 0, "alarms_suppressed": 0, "work_orders_created": 0}),
    }


def _pick_column(columns, candidates: tuple[str, ...]) -> Optional[str]:
    lower_map = {str(c).strip().lower(): c for c in columns}
    for cand in candidates:
        if cand in lower_map:
            return lower_map[cand]
    return None


def _utc_datetimes(times):
    """把 pandas 时间列（`pd.to_datetime(..., utc=True)` 的结果）批量转成 UTC datetime 列表。

    原来是逐行 `pd.Timestamp(x).replace(tzinfo=utc)`：每行要建两个 Python 对象，
    20 万行实测 771 ms。`Series.dt.to_pydatetime()` 走 pandas 的 C 实现，同样
    20 万行 51 ms——而且直接给出带 UTC 时区的 datetime，正好是库列要的类型。

    无法解析的时间戳会变成 NaT，调用方用 `times.isna()` 的布尔掩码跳过，
    不必在这里逐元素判断。
    """
    return list(times.dt.to_pydatetime())


def _dataframe_to_measurements(df, device_id: int, import_id: int, time_column: Optional[str] = None,
                               *, lightweight: bool = False):
    """Turn an uploaded CSV/Excel DataFrame into Measurement rows.

    Supports two common layouts from the Data-import page:
      - "wide": one timestamp column + one numeric column per analyzer component
        (e.g. Time, Nitrogen, Methane, Ethane, ...)
      - "long": explicit component/value columns, one reading per row
        (e.g. Time, Component, Value)

    `lightweight=True` returns `Reading` objects instead of ORM `Measurement`: 批量导入
    只把它们当数据搬运，不需要 session 语义，而声明式构造器每个实例要付 6 次属性
    事件的钱（60k 行约 1 s）。实时/单条写入仍走 ORM（要被 response_model 返回、
    也可能被调用方 add 进 session）。

    Returns (rows, columns_detected, time_col_name, fmt, warnings).
    """
    import pandas as pd

    if df.empty or len(df.columns) == 0:
        raise ValueError("File has no columns")

    time_col = time_column if time_column in df.columns else None
    if time_col is None:
        time_col = _pick_column(df.columns, _TIME_COLUMN_CANDIDATES)
    if time_col is None:
        time_col = df.columns[0]  # fall back: assume the first column is the timestamp

    times = pd.to_datetime(df[time_col], errors="coerce", utc=True)
    if times.isna().all():
        raise ValueError(
            f"Could not parse any timestamps from column '{time_col}'. "
            "Include a Time/Timestamp/时间 column, or pass time_column explicitly."
        )

    warnings: list[str] = []
    n_bad_time = int(times.isna().sum())
    if n_bad_time:
        warnings.append(f"{n_bad_time} row(s) had an unparseable timestamp and were skipped")

    comp_col = _pick_column(df.columns, _COMPONENT_COLUMN_CANDIDATES)
    value_col = _pick_column(df.columns, _VALUE_COLUMN_CANDIDATES)

    # 行构造器（循环内不分支）：ORM 版给"导入即分析"等需要 session 语义的调用方，
    # Reading 版给纯批量导入。
    if lightweight:
        def build(ts, comp: str, val: float):
            return Reading(ts, device_id, comp, val, "good", import_id)
    else:
        def build(ts, comp: str, val: float):
            return Measurement(time=ts, device_id=device_id, component_name=comp,
                               value=val, quality="good", import_id=import_id)

    rows: list = []
    time_mask = ~times.isna().to_numpy()   # numpy 布尔数组，逐行判断 O(1)
    datetimes = _utc_datetimes(times)

    if comp_col is not None and value_col is not None:
        fmt = "long"
        columns_detected = [comp_col, value_col]
        values = pd.to_numeric(df[value_col], errors="coerce")
        n_bad_value = int(values.isna().sum())
        if n_bad_value:
            warnings.append(f"{n_bad_value} row(s) had a non-numeric value and were skipped")
        # 同 wide 分支：用 numpy 数组按下标遍历，避免 pandas 标量访问开销
        comp_values = df[comp_col].to_numpy(dtype=object)
        val_values = values.to_numpy(dtype="float64", na_value=float("nan"))
        for i in range(len(datetimes)):
            if not time_mask[i] or val_values[i] != val_values[i]:
                continue
            comp = comp_values[i]
            comp_name = "" if comp is None else str(comp).strip()
            if not comp_name or comp_name.lower() == "nan":
                continue
            rows.append(build(datetimes[i], comp_name, float(val_values[i])))
    else:
        fmt = "wide"
        value_cols = [c for c in df.columns if c != time_col and pd.api.types.is_numeric_dtype(df[c])]
        if not value_cols:
            # last resort: try to coerce every non-time column to numeric
            for c in df.columns:
                if c == time_col:
                    continue
                coerced = pd.to_numeric(df[c], errors="coerce")
                if coerced.notna().any():
                    df[c] = coerced
                    value_cols.append(c)
        if not value_cols:
            raise ValueError(
                "No numeric measurement columns detected. Expected either one numeric "
                "column per component, or Component/Value columns."
            )
        columns_detected = [str(c) for c in value_cols]
        # 性能：原来每格用 df[c].iloc[i] + times.iloc[i] 取标量，pandas 的标量访问
        # 每次都有路由开销，2 万行 × N 列就是十万次，实测把导入压到 3.7k 行/秒。
        # 转成 numpy 数组按下标取值（同一语义），时间戳每行只取一次而不是每列一次。
        # 列名与浮点数组先配对，避免内层循环里做 str(c).strip() 和字典查找。
        col_pairs = [(str(c).strip(), df[c].to_numpy(dtype="float64", na_value=float("nan")))
                     for c in value_cols]
        for i in range(len(datetimes)):
            if not time_mask[i]:
                continue
            ts = datetimes[i]
            for name, arr in col_pairs:
                v = arr[i]
                if v != v:  # NaN
                    continue
                rows.append(build(ts, name, float(v)))

    return rows, columns_detected, str(time_col), fmt, warnings


@router.post("/import", response_model=ImportResult, status_code=201, dependencies=[Depends(require_permission("measurement.import"))])
async def import_measurements_file(
    device_id: int = Form(...),
    file: UploadFile = File(...),
    time_column: Optional[str] = Form(None, description="Override auto-detected timestamp column name"),
    db: Session = Depends(get_db),
    user: User = Depends(get_current_user),
):
    """Import measurements from an uploaded CSV/Excel file (Data page 数据导入).

    Auto-detects the timestamp column plus either per-component numeric columns
    ("wide" layout) or explicit Component/Value columns ("long" layout), and bulk
    -inserts the readings so they immediately feed AI Center diagnosis/prediction/
    health-score, which all read straight from the `measurements` table.
    """
    if not db.get(Device, device_id):
        raise HTTPException(status_code=404, detail="Device not found")

    upload = await read_upload(file)  # name sanitising, ext whitelist, capped read, content sniffing, audit note
    raw, filename, ext = upload.raw, upload.filename, upload.ext

    import pandas as pd

    try:
        if ext == "csv":
            df = pd.read_csv(io.BytesIO(raw), nrows=csv_row_cap())
        else:
            df = pd.read_excel(io.BytesIO(raw))
    except Exception as e:
        raise HTTPException(status_code=400, detail=f"Could not parse file: {e}")
    check_dataframe(df)

    if df.empty:
        raise HTTPException(status_code=400, detail="File has no data rows")

    import_row = MeasurementImport(
        file_name=filename,
        device_id=device_id,
        row_count=len(df),
        column_count=len(df.columns),
        status="processing",
        source="local",
        uploaded_by=user.id,
    )
    db.add(import_row)
    db.commit()
    db.refresh(import_row)

    try:
        # 文件导入只做"解析→质量评估→写库"，不把行对象返回给调用方，
        # 因此用 Reading（轻量行）而不是 ORM 实例：60k 行省掉约 0.9 s 的构造开销。
        rows, columns_detected, used_time_col, fmt, warnings = _dataframe_to_measurements(
            df, device_id, import_row.id, time_column, lightweight=True
        )
    except ValueError as e:
        import_row.status = "failed"
        db.commit()
        raise HTTPException(status_code=400, detail=str(e))

    if not rows:
        import_row.status = "failed"
        db.commit()
        raise HTTPException(status_code=400, detail="No valid measurement rows found after parsing")

    device = db.get(Device, device_id)
    # deduplicate=False：文件导入走写入层的幂等 upsert（见 test_measurement_import_idempotent：
    # 现场重复导入是常态，重导是为了修正值，已入库的点应更新而不是被拦截；质量门仍生效）。
    dq = data_quality.validate_batch_readings(db, device, rows, realtime=False, deduplicate=False)
    try:
        # 安全报告 M-05：批量写入的磁盘熔断（见 retention.ensure_disk_room_for_bulk_write）。
        from app.services.retention import ensure_disk_room_for_bulk_write

        ensure_disk_room_for_bulk_write()
        out = data_chain.process_readings(db, device, dq.accepted, realtime=False) if dq.accepted else None
    except IntegrityError as exc:
        # 写入层已做幂等 upsert；这里兜的是其它约束（如 import_id 外键、历史库
        # 缺少首列主键等），绝不能再让用户看到 500 + 堆栈。
        db.rollback()
        logger.warning("measurement import failed (constraint): %s", exc)
        try:
            failed = db.get(MeasurementImport, import_row.id)
            if failed is not None:
                failed.status = "failed"
                db.commit()
        except Exception:  # noqa: BLE001
            db.rollback()
        raise HTTPException(
            status_code=409,
            detail="导入的数据与已有记录冲突，本次导入已回滚，数据库未被修改。"
                   "请检查文件中的时间戳与测点名称后重试。",
        ) from exc
    if dq.blocked or dq.abnormal:
        warnings.append(
            f"数据质量: 接收 {dq.received} / 入库 {len(dq.accepted)} / 异常 {dq.abnormal} / 拦截 {dq.blocked}"
        )
    import_row.status = "done"
    db.commit()

    logger.info(
        "Imported %d/%d measurement rows for device=%s from %s (%s layout, columns=%s)",
        len(dq.accepted), dq.received, device_id, filename, fmt, columns_detected,
    )

    return ImportResult(
        import_id=import_row.id,
        file_name=filename,
        device_id=device_id,
        row_count=len(df),
        rows_inserted=len(dq.accepted),
        columns_detected=columns_detected,
        time_column=used_time_col,
        format=fmt,
        status="done",
        warnings=warnings,
        quality_stats=dq.stats(),
    )


@router.delete("/imports/{import_id}", status_code=204)
def delete_import_batch(
    import_id: int,
    db: Session = Depends(get_db),
    # P0（1.0.13）：删数据须有 data.delete（仅 admin 角色与超管）。
    # 1.0.12 里 measurements.py 没有任何删除端点，这是补上的唯一删数据入口。
    user: User = Depends(require_permission("data.delete")),
):
    """删除一个导入批次及其全部测量行（只删这批数据，不动其它批次与设备）。

    云同步来的批次也能删：删的是本地已入库的行，下次同步可能把同一批
    数据重新导进来。删除操作本身由审计中间件记录（写操作全量审计）。
    """
    imp = db.get(MeasurementImport, import_id)
    if not imp:
        raise HTTPException(status_code=404, detail="Import batch not found")
    db.execute(delete(Measurement).where(Measurement.import_id == import_id))
    db.delete(imp)
    db.commit()
    logger.info("Deleted import batch %s (%s) and its measurement rows", import_id, imp.file_name)
    return Response(status_code=204)


@router.get("", response_model=list[MeasurementOut])
def query_measurements(
    db: Session = Depends(get_db),
    device_id: int = Query(...),
    component_name: Optional[str] = None,
    hours: int = Query(24, ge=1, le=_MAX_LOOKBACK_HOURS, description="Look-back window in hours"),
    limit: int = Query(2000, le=10000),
):
    since = datetime.now(timezone.utc) - timedelta(hours=hours)
    stmt = select(Measurement).where(Measurement.device_id == device_id, Measurement.time >= since)
    if component_name:
        stmt = stmt.where(Measurement.component_name == component_name)
    stmt = stmt.order_by(Measurement.time.asc()).limit(limit)
    return db.scalars(stmt).all()


@router.get("/trend", response_model=list[TrendSeries])
def get_trend(
    db: Session = Depends(get_db),
    device_id: int = Query(...),
    components: list[str] = Query(..., description="One or more component names, e.g. Nitrogen"),
    hours: int = Query(24, ge=1, le=_MAX_LOOKBACK_HOURS),
    # Perf opt (report item 7, 2026-11-09): this endpoint previously had no
    # row cap at all — at 1 sample/second, 24h is 86,400 rows per component.
    # Default 5,000 points per component bounds the response; raise it
    # explicitly (max 20,000) if a caller really needs full resolution.
    limit: int = Query(5000, ge=1, le=20000, description="Max points returned per component"),
):
    """Used by the Data > Trend page and Data Analysis curve rendering."""
    if not db.get(Device, device_id):
        raise HTTPException(status_code=404, detail="Device not found")
    since = datetime.now(timezone.utc) - timedelta(hours=hours)
    series: list[TrendSeries] = []
    for comp in components:
        # Newest `limit` points, returned in chronological order: the window
        # can hold far more rows than the cap, and the trend page cares about
        # the recent curve, not the oldest slice of the window.
        rows = db.scalars(
            select(Measurement)
            .where(
                Measurement.device_id == device_id,
                Measurement.component_name == comp,
                Measurement.time >= since,
            )
            .order_by(Measurement.time.desc())
            .limit(limit)
        ).all()
        rows = list(reversed(rows))
        series.append(
            TrendSeries(
                component_name=comp,
                points=[TrendPoint(time=r.time, value=r.value) for r in rows],
            )
        )
    return series


def _source_of(imp: Optional[MeasurementImport]) -> str:
    return imp.source if imp is not None and imp.source else "local"


@router.get("/components", response_model=list[str])
def list_components(
    db: Session = Depends(get_db),
    device_id: int = Query(...),
    source: Optional[str] = Query(None, pattern="^(local|cloud)$"),
):
    """Distinct component names that have data for a device — fills the Data > Trend
    "curve field" dropdown from real data (including data synced from 云数据)."""
    stmt = select(Measurement.component_name).where(Measurement.device_id == device_id)
    if source:
        stmt = stmt.join(MeasurementImport, Measurement.import_id == MeasurementImport.id)
        stmt = stmt.where(MeasurementImport.source == source)
    return sorted(db.scalars(stmt.distinct()).all())


@router.get("/history", response_model=HistoryPage)
def measurement_history(
    db: Session = Depends(get_db),
    device_id: Optional[int] = None,
    component_name: Optional[str] = None,
    source: Optional[str] = Query(None, pattern="^(local|cloud)$", description="local=手动导入, cloud=云数据同步"),
    external_database_id: Optional[int] = Query(None, description="只看某个云数据库同步进来的数据"),
    import_id: Optional[int] = None,
    start: Optional[datetime] = None,
    end: Optional[datetime] = None,
    limit: int = Query(50, ge=1, le=1000),
    offset: int = Query(0, ge=0),
):
    """Data > 历史数据: paged raw readings with their origin. Rows written by a cloud
    sync (云数据) carry the cloud database name; rows from uploads carry the file name.
    Rows without an import batch (realtime ingest / older data) count as local."""
    conds = []
    if device_id is not None:
        conds.append(Measurement.device_id == device_id)
    if component_name:
        conds.append(Measurement.component_name == component_name)
    if start is not None:
        conds.append(Measurement.time >= start)
    if end is not None:
        conds.append(Measurement.time <= end)
    if import_id is not None:
        conds.append(Measurement.import_id == import_id)
    if external_database_id is not None:
        conds.append(MeasurementImport.external_database_id == external_database_id)
    if source == "cloud":
        conds.append(MeasurementImport.source == "cloud")
    elif source == "local":
        conds.append((MeasurementImport.id.is_(None)) | (MeasurementImport.source != "cloud"))

    base = (
        select(Measurement, MeasurementImport, Device.device_code, ExternalDatabase.name)
        .outerjoin(MeasurementImport, Measurement.import_id == MeasurementImport.id)
        .outerjoin(ExternalDatabase, MeasurementImport.external_database_id == ExternalDatabase.id)
        .outerjoin(Device, Measurement.device_id == Device.id)
    )
    count_stmt = (
        select(func.count())
        .select_from(Measurement)
        .outerjoin(MeasurementImport, Measurement.import_id == MeasurementImport.id)
    )
    for c in conds:
        base = base.where(c)
        count_stmt = count_stmt.where(c)
    total = db.scalar(count_stmt) or 0
    rows = db.execute(base.order_by(Measurement.time.desc()).limit(limit).offset(offset)).all()
    items = [
        HistoryRow(
            time=m.time,
            device_id=m.device_id,
            device_code=code,
            component_name=m.component_name,
            value=m.value,
            quality=m.quality,
            source=_source_of(imp),
            import_id=m.import_id,
            source_name=(db_name if imp is not None and imp.source == "cloud" else (imp.file_name if imp is not None else None)),
        )
        for m, imp, code, db_name in rows
    ]
    return HistoryPage(total=total, limit=limit, offset=offset, items=items)


@router.get("/imports", response_model=list[ImportBatchOut])
def list_import_batches(
    db: Session = Depends(get_db),
    source: Optional[str] = Query(None, pattern="^(local|cloud)$"),
    limit: int = Query(30, ge=1, le=200),
):
    """Data > 导入记录: manual uploads and 云数据 syncs together, newest first."""
    stmt = (
        select(MeasurementImport, Device.device_code, ExternalDatabase.name)
        .outerjoin(Device, MeasurementImport.device_id == Device.id)
        .outerjoin(ExternalDatabase, MeasurementImport.external_database_id == ExternalDatabase.id)
    )
    if source:
        stmt = stmt.where(MeasurementImport.source == source)
    stmt = stmt.order_by(MeasurementImport.id.desc()).limit(limit)
    result = db.execute(stmt).all()
    ids = [imp.id for imp, _, _ in result]
    stored: dict[int, int] = {}
    if ids:
        for iid, n in db.execute(
            select(Measurement.import_id, func.count()).where(Measurement.import_id.in_(ids)).group_by(Measurement.import_id)
        ).all():
            stored[iid] = n
    return [
        ImportBatchOut(
            id=imp.id,
            file_name=imp.file_name,
            device_id=imp.device_id,
            device_code=code,
            row_count=imp.row_count,
            column_count=imp.column_count,
            status=imp.status,
            source=imp.source or "local",
            external_database_id=imp.external_database_id,
            external_database_name=db_name,
            rows_stored=stored.get(imp.id, 0),
            created_at=imp.created_at,
        )
        for imp, code, db_name in result
    ]
