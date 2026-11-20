"""Calibration API (AIMS 1.0.13 P2) — the DeviceCalibrationRecord model existed
since 1.0.0 as a dead model (no routes, no service read it). This router makes
it a real flow: CRUD, standard-gas fields, next-due tracking, drift trend.

Write endpoints (POST/PATCH/DELETE) require calibration.write (P0, 1.0.13
merge); read endpoints require only a logged-in user.
"""
from datetime import date, datetime, timedelta, timezone
from typing import Optional

from fastapi import APIRouter, Depends, HTTPException, Query
from sqlalchemy import select
from sqlalchemy.orm import Session

from app.api.deps import get_current_user, get_db, require_permission
from app.api.pagination import LimitQuery, SkipQuery
from app.models.device import Device, DeviceCalibrationRecord
from app.models.system import User
from app.schemas.calibration import (
    CalibrationDueOut,
    CalibrationRecordCreate,
    CalibrationRecordOut,
    CalibrationRecordUpdate,
    CalibrationTrendOut,
    CalibrationTrendPoint,
)

router = APIRouter(prefix="/calibration", tags=["Calibration"])

DUE_WINDOW_DAYS = 7


def _check_gas_not_expired(gas_expires_at: Optional[date]) -> None:
    """Expired standard gas is rejected (400), not warned-and-stored: an
    expired reference gas invalidates the calibration result."""
    if gas_expires_at is not None and gas_expires_at < date.today():
        raise HTTPException(
            status_code=400,
            detail=f"Standard gas expired on {gas_expires_at.isoformat()}; use a valid gas batch",
        )


def _deviation_of(rec: DeviceCalibrationRecord) -> Optional[float]:
    v = rec.deviation_after if rec.deviation_after is not None else rec.deviation
    return float(v) if v is not None else None


def _apply_next_due(db: Session, device: Device, next_due: Optional[date]) -> None:
    if next_due is not None:
        device.next_due = next_due


# ------------------------------------------------------------------ create --
@router.post("/", response_model=CalibrationRecordOut, status_code=201)
def create_record(
    payload: CalibrationRecordCreate,
    db: Session = Depends(get_db),
    user: User = Depends(require_permission("calibration.write")),
):
    device = db.get(Device, payload.device_id)
    if not device:
        raise HTTPException(status_code=404, detail="Device not found")
    _check_gas_not_expired(payload.gas_expires_at)
    data = payload.model_dump(exclude_unset=True)
    next_due = data.pop("next_due", None)
    rec = DeviceCalibrationRecord(**data)
    if rec.calibrated_at is None:
        rec.calibrated_at = datetime.now(timezone.utc)
    db.add(rec)
    _apply_next_due(db, device, next_due)
    db.commit()
    db.refresh(rec)
    return rec


# -------------------------------------------------------------------- due --
@router.get("/due", response_model=list[CalibrationDueOut])
def list_due(
    days: int = Query(DUE_WINDOW_DAYS, ge=1, le=90, description="Due within this many days (overdue included)"),
    db: Session = Depends(get_db),
    user: User = Depends(get_current_user),
):
    """Devices whose next calibration is due within `days` (default 7),
    overdue ones included first by due date."""
    from app.services.external_scheduler import scan_calibration_due

    return scan_calibration_due(db, days=days)


# ------------------------------------------------------------------- trend --
@router.get("/{device_id}/trend", response_model=CalibrationTrendOut)
def calibration_trend(
    device_id: int,
    component_name: Optional[str] = None,
    db: Session = Depends(get_db),
    user: User = Depends(get_current_user),
):
    """Drift trend for one device: deviation series in time order plus a drift
    slope. Algorithm: ordinary least-squares regression of deviation against
    days since the first record (unit: deviation/day); first_last_diff (last
    minus first deviation) is reported alongside as a cross-check. With fewer
    than 2 points the slope is null — a slope cannot be computed, so none is
    invented. Direction is the sign of the slope (stable when |slope| < 1e-9)."""
    device = db.get(Device, device_id)
    if not device:
        raise HTTPException(status_code=404, detail="Device not found")
    stmt = select(DeviceCalibrationRecord).where(DeviceCalibrationRecord.device_id == device_id)
    if component_name:
        stmt = stmt.where(DeviceCalibrationRecord.component_name == component_name)
    recs = db.scalars(stmt.order_by(DeviceCalibrationRecord.calibrated_at.asc(), DeviceCalibrationRecord.id.asc())).all()
    points = [
        CalibrationTrendPoint(
            calibration_id=r.id,
            calibrated_at=r.calibrated_at,
            deviation=_deviation_of(r),
            result=r.result,
        )
        for r in recs
    ]
    slope: Optional[float] = None
    first_last_diff = 0.0
    usable = [(p.calibrated_at, p.deviation) for p in points
              if p.calibrated_at is not None and p.deviation is not None]
    if len(usable) >= 2:
        t0 = usable[0][0]
        xs = [(t - t0).total_seconds() / 86400.0 for t, _ in usable]
        ys = [d for _, d in usable]
        mx = sum(xs) / len(xs)
        my = sum(ys) / len(ys)
        sxx = sum((x - mx) ** 2 for x in xs)
        slope = sum((x - mx) * (y - my) for x, y in zip(xs, ys)) / sxx if sxx else 0.0
        first_last_diff = ys[-1] - ys[0]
    direction = "stable"
    if slope is not None:
        if slope > 1e-9:
            direction = "increasing"
        elif slope < -1e-9:
            direction = "decreasing"
    return CalibrationTrendOut(
        device_id=device.id, device_code=device.device_code, component_name=component_name,
        n=len(points), points=points, slope_per_day=slope,
        first_last_diff=first_last_diff, direction=direction,
    )


# -------------------------------------------------------------------- list --
@router.get("/", response_model=list[CalibrationRecordOut])
def list_records(
    db: Session = Depends(get_db),
    user: User = Depends(get_current_user),
    device_id: Optional[int] = None,
    component_name: Optional[str] = None,
    result: Optional[str] = None,
    skip: int = SkipQuery,
    limit: int = LimitQuery(100),
):
    stmt = select(DeviceCalibrationRecord)
    if device_id:
        stmt = stmt.where(DeviceCalibrationRecord.device_id == device_id)
    if component_name:
        stmt = stmt.where(DeviceCalibrationRecord.component_name == component_name)
    if result:
        stmt = stmt.where(DeviceCalibrationRecord.result == result)
    stmt = stmt.order_by(
        DeviceCalibrationRecord.calibrated_at.desc(), DeviceCalibrationRecord.id.desc()
    ).offset(skip).limit(limit)
    return db.scalars(stmt).all()


# ------------------------------------------------------------- get/update --
@router.get("/{record_id}", response_model=CalibrationRecordOut)
def get_record(record_id: int, db: Session = Depends(get_db), user: User = Depends(get_current_user)):
    rec = db.get(DeviceCalibrationRecord, record_id)
    if not rec:
        raise HTTPException(status_code=404, detail="Calibration record not found")
    return rec


@router.patch("/{record_id}", response_model=CalibrationRecordOut)
def update_record(
    record_id: int,
    payload: CalibrationRecordUpdate,
    db: Session = Depends(get_db),
    user: User = Depends(require_permission("calibration.write")),
):
    rec = db.get(DeviceCalibrationRecord, record_id)
    if not rec:
        raise HTTPException(status_code=404, detail="Calibration record not found")
    data = payload.model_dump(exclude_unset=True)
    next_due = data.pop("next_due", None)
    if "gas_expires_at" in data:
        _check_gas_not_expired(data["gas_expires_at"])
    for field, value in data.items():
        setattr(rec, field, value)
    if next_due is not None:
        device = db.get(Device, rec.device_id)
        if device is not None:
            _apply_next_due(db, device, next_due)
    db.commit()
    db.refresh(rec)
    return rec


@router.delete("/{record_id}", response_model=CalibrationRecordOut)
def delete_record(record_id: int, db: Session = Depends(get_db), user: User = Depends(require_permission("calibration.write"))):
    rec = db.get(DeviceCalibrationRecord, record_id)
    if not rec:
        raise HTTPException(status_code=404, detail="Calibration record not found")
    db.delete(rec)
    db.commit()
    return rec
