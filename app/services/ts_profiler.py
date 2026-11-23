"""工业时间序列前置质量门控与形态剖析器（阶段 C，任务书 7.2 节）。

所有预测与异常检测模型在执行前必须先过这道门控：时间戳必填、UTC 对齐、
乱序去重排序、不规则采样显式重采样（缺失保留为 NaN 并计入缺失率，不伪造
数值），并识别数据冻结 / 阶跃 / 长期漂移 / 主周期。未通过门控的序列
``is_usable_for_ai=False`` 并给出拒绝原因，下游应拒绝输出不可靠结论。

与 ``app/services/data_quality.py`` 的口径对齐与差异：
- 冻结（flatline）语义与 data_quality 一致：连续 ``FLATLINE_N`` 个完全相同的
  **非零**值（零常见于「该组分不存在」，不算冻结）。阈值直接复用
  ``data_quality.FLATLINE_N``，不在本模块另设一套。参考底稿用滚动标准差
  ≈0 判定，会把连续零值误判为冻结，故不采用。
- data_quality 是逐点在线评估（每条读数一个 quality），本模块是窗口级
  离线体检（一段序列一个报告），两者互补、不互相替代。
- 缺失处理与底稿的差异：底稿对短时缺失做线性插值；本模块不插值——
  重采样后的空 bin 保持 NaN，计入 missing_ratio 后从对齐序列中剔除，
  避免把伪造数值喂给预测/异常模型。
"""
from __future__ import annotations

import logging
from dataclasses import dataclass, field
from datetime import datetime
from typing import Optional

import numpy as np
import pandas as pd

from app.services.data_quality import FLATLINE_N

logger = logging.getLogger("aims.ts_profiler")


@dataclass
class TimeSeriesQualityReport:
    """时间序列前置体检报告（窗口级）。"""

    tag: str
    sample_count: int
    start_time: Optional[datetime]
    end_time: Optional[datetime]
    expected_interval_sec: float
    is_regular_sampling: bool
    irregular_ratio: float  # 采样间隔偏离容差的比例
    missing_ratio: float  # 重采样对齐后的缺失点占比
    is_frozen: bool  # 是否存在数据冻结（连续相同非零值，见模块 docstring）
    frozen_duration_sec: float
    has_step_change: bool  # 是否检测到阶跃突变
    step_change_indices: list[int] = field(default_factory=list)
    drift_slope_per_hour: float = 0.0  # 长期漂移斜率（单位/小时）
    dominant_period_sec: Optional[float] = None  # ACF 检出的主周期
    is_usable_for_ai: bool = True
    rejection_reasons: list[str] = field(default_factory=list)


class TimeSeriesProfiler:
    """工业时间序列前置质量与形态分析器。"""

    def __init__(
        self,
        expected_interval_sec: float = 60.0,
        max_missing_ratio: float = 0.25,
        freeze_min_points: int = FLATLINE_N,
    ):
        self.expected_interval_sec = max(1.0, float(expected_interval_sec))
        self.max_missing_ratio = float(max_missing_ratio)
        # 默认复用 data_quality 的冻结阈值，保持全站同一口径
        self.freeze_min_points = max(3, int(freeze_min_points))

    def profile_and_align(
        self,
        tag: str,
        timestamps: list[datetime],
        values: list[float],
        expected_interval_sec: Optional[float] = None,
        resample_if_irregular: bool = True,
    ) -> tuple[pd.Series, TimeSeriesQualityReport]:
        """校验时间戳、重采样对齐并生成体检报告。

        返回 (对齐后序列, 报告)。对齐后序列已去重排序、UTC 索引、剔除
        缺失 bin（不插值伪造）；报告中的 missing_ratio 按重采样后的完整
        网格计算。时间戳必填：长度不匹配或样本过少直接拒绝。
        """
        interval = max(1.0, float(expected_interval_sec)) if expected_interval_sec else self.expected_interval_sec
        if len(timestamps) < 5 or len(timestamps) != len(values):
            report = TimeSeriesQualityReport(
                tag=tag,
                sample_count=len(timestamps),
                start_time=timestamps[0] if timestamps else None,
                end_time=timestamps[-1] if timestamps else None,
                expected_interval_sec=interval,
                is_regular_sampling=False,
                irregular_ratio=1.0,
                missing_ratio=1.0,
                is_frozen=False,
                frozen_duration_sec=0.0,
                has_step_change=False,
                is_usable_for_ai=False,
                rejection_reasons=["有效样本点不足（少于5个）或时间戳与数值长度不匹配"],
            )
            return pd.Series(dtype=float), report

        # 1. UTC 时间索引；重复时间戳按到达顺序保留最后一条，再乱序重排
        #    （必须先去重后排序：sort_values 默认不稳定，先排序会让 keep="last" 语义漂移）
        df = pd.DataFrame({"ts": pd.to_datetime(timestamps, utc=True), "val": values})
        df = df.dropna(subset=["ts"]).drop_duplicates(subset=["ts"], keep="last").sort_values("ts")
        df["val"] = pd.to_numeric(df["val"], errors="coerce")
        raw_series = pd.Series(df["val"].values, index=df["ts"])

        # 2. 采样间隔一致性（容差 ±20%）
        deltas = raw_series.index.to_series().diff().dt.total_seconds().dropna()
        tolerance = interval * 0.20
        irregular_mask = (deltas - interval).abs() > tolerance
        irregular_ratio = float(irregular_mask.mean()) if len(deltas) > 0 else 0.0
        is_regular = irregular_ratio <= 0.10

        # 3. 不规则采样显式重采样对齐；空 bin 保持 NaN（显式缺失，不伪造）
        if resample_if_irregular and not is_regular:
            aligned = raw_series.resample(f"{int(interval)}s").mean()
        else:
            aligned = raw_series

        missing_ratio = float(aligned.isna().mean()) if len(aligned) > 0 else 1.0
        cleaned = aligned.dropna()

        # 4. 数据冻结：连续相同非零值的最长游程（与 data_quality.flatline 同口径）
        is_frozen, frozen_sec = self._detect_flatline(cleaned, interval)

        # 5. 阶跃变化：一阶差分 + MAD 稳健阈值
        step_indices = self._detect_steps(cleaned)

        # 6. 长期漂移：线性拟合斜率/小时
        drift_per_hour = 0.0
        if len(cleaned) >= 10:
            hours = (cleaned.index - cleaned.index[0]).total_seconds().values / 3600.0
            if hours[-1] > 0:
                slope, _ = np.polyfit(hours, cleaned.values, 1)
                drift_per_hour = float(slope)

        # 7. 主周期：ACF 显著峰
        dominant_period = self._detect_dominant_period(cleaned, interval)

        # 8. 可用性熔断判定
        reasons: list[str] = []
        if missing_ratio > self.max_missing_ratio:
            reasons.append(f"数据缺失率过高({missing_ratio:.1%} > {self.max_missing_ratio:.1%})")
        if is_frozen:
            reasons.append(f"检测到传感器或通讯数据冻结(持续约 {frozen_sec:.0f} 秒)")
        if len(cleaned) < 10:
            reasons.append("重采样对齐后有效数据点少于 10 个")

        report = TimeSeriesQualityReport(
            tag=tag,
            sample_count=len(cleaned),
            start_time=cleaned.index[0].to_pydatetime() if len(cleaned) else None,
            end_time=cleaned.index[-1].to_pydatetime() if len(cleaned) else None,
            expected_interval_sec=interval,
            is_regular_sampling=is_regular,
            irregular_ratio=round(irregular_ratio, 4),
            missing_ratio=round(missing_ratio, 4),
            is_frozen=is_frozen,
            frozen_duration_sec=frozen_sec,
            has_step_change=len(step_indices) > 0,
            step_change_indices=step_indices,
            drift_slope_per_hour=round(drift_per_hour, 6),
            dominant_period_sec=dominant_period,
            is_usable_for_ai=len(reasons) == 0,
            rejection_reasons=reasons,
        )
        return cleaned, report

    def _detect_flatline(self, series: pd.Series, interval: float) -> tuple[bool, float]:
        """连续相同非零值的最长游程 >= freeze_min_points 即冻结。

        与 data_quality.ComponentAssessor 的 flatline 判定一致（完全相同、
        非零）；时长按游程首尾时间戳跨度 + 一个采样周期估算。
        """
        vals = series.values
        if len(vals) < self.freeze_min_points:
            return False, 0.0
        best_run = 1
        run = 1
        best_end = 0
        for i in range(1, len(vals)):
            if vals[i] == vals[i - 1] and vals[i] != 0:
                run += 1
                if run > best_run:
                    best_run, best_end = run, i
            else:
                run = 1
        if best_run < self.freeze_min_points:
            return False, 0.0
        start_idx = best_end - best_run + 1
        span = (series.index[best_end] - series.index[start_idx]).total_seconds()
        return True, float(span + interval)

    @staticmethod
    def _detect_steps(series: pd.Series) -> list[int]:
        diffs = series.diff().dropna()
        if len(diffs) < 5:
            return []
        med_diff = float(np.median(diffs))
        mad = float(np.median(np.abs(diffs - med_diff))) or 1e-6
        z_diff = np.abs(diffs - med_diff) / (1.4826 * mad)
        return [int(i) for i in np.where(z_diff > 6.0)[0]]

    @staticmethod
    def _detect_dominant_period(series: pd.Series, interval: float) -> Optional[float]:
        n = len(series)
        if n < 30:
            return None
        detrended = series.values - np.mean(series.values)
        if np.std(detrended) < 1e-6:
            return None
        acf = np.correlate(detrended, detrended, mode="full")[n - 1:]
        if acf[0] == 0:
            return None
        acf = acf / acf[0]
        for lag in range(4, n // 2):
            if acf[lag] > 0.5 and acf[lag] > acf[lag - 1] and acf[lag] >= acf[lag + 1]:
                return float(lag * interval)
        return None
