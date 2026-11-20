"""Schemas for the calibration flow (AIMS 1.0.13 P2)."""
from datetime import date, datetime
from typing import Optional

from pydantic import BaseModel, Field


class CalibrationRecordCreate(BaseModel):
    device_id: int
    component_name: Optional[str] = None
    calibrated_at: Optional[datetime] = None
    calibration_gas: Optional[str] = None
    result: Optional[str] = None
    deviation: Optional[float] = None
    operator: Optional[str] = None
    notes: Optional[str] = None
    gas_batch: Optional[str] = None
    gas_concentration: Optional[float] = None
    gas_expires_at: Optional[date] = None
    deviation_before: Optional[float] = None
    deviation_after: Optional[float] = None
    # 下次标定到期日：随本次标定一起写入设备的 next_due（不填则不动设备）。
    next_due: Optional[date] = None


class CalibrationRecordUpdate(BaseModel):
    component_name: Optional[str] = None
    calibrated_at: Optional[datetime] = None
    calibration_gas: Optional[str] = None
    result: Optional[str] = None
    deviation: Optional[float] = None
    operator: Optional[str] = None
    notes: Optional[str] = None
    gas_batch: Optional[str] = None
    gas_concentration: Optional[float] = None
    gas_expires_at: Optional[date] = None
    deviation_before: Optional[float] = None
    deviation_after: Optional[float] = None
    next_due: Optional[date] = None


class CalibrationRecordOut(BaseModel):
    id: int
    device_id: int
    component_name: Optional[str] = None
    calibrated_at: Optional[datetime] = None
    calibration_gas: Optional[str] = None
    result: Optional[str] = None
    deviation: Optional[float] = None
    operator: Optional[str] = None
    notes: Optional[str] = None
    gas_batch: Optional[str] = None
    gas_concentration: Optional[float] = None
    gas_expires_at: Optional[date] = None
    deviation_before: Optional[float] = None
    deviation_after: Optional[float] = None

    class Config:
        from_attributes = True


class CalibrationDueOut(BaseModel):
    device_id: int
    device_code: str
    device_name: Optional[str] = None
    next_due: date
    days_left: int  # 负数 = 已过期
    overdue: bool


class CalibrationTrendPoint(BaseModel):
    calibration_id: int
    calibrated_at: Optional[datetime] = None
    deviation: Optional[float] = None
    result: Optional[str] = None


class CalibrationTrendOut(BaseModel):
    device_id: int
    device_code: str
    component_name: Optional[str] = None
    n: int
    points: list[CalibrationTrendPoint]
    # 漂移斜率算法：偏差对“距首条记录的天数”做最小二乘线性回归（单位：偏差/天）。
    # < 2 条记录时 slope_per_day 为 null（算不出斜率，不编造）。
    slope_per_day: Optional[float] = None
    first_last_diff: float = 0.0  # 末条偏差 - 首条偏差（与回归互为印证）
    direction: str = "stable"  # increasing | decreasing | stable
