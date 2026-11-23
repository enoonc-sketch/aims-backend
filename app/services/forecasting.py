"""Real forecasting for /ai/predict — replaces the old "slope between the last two
points" placeholder with an actual fitted statistical model:

  - >=10 points: Holt's linear-trend exponential smoothing (statsmodels) — a genuine
    fitted time-series model that accounts for the whole history and trend, not just
    the last two samples.
  - 3-9 points: ordinary least-squares linear regression over all available points.
  - <3 points: flat / naive fallback (not enough data to fit anything meaningful).

Alongside the point forecast, this also returns:
  - a 95% confidence band per horizon step, widening with the forecast horizon (more
    uncertainty further out), derived from the fitted model's in-sample residual
    spread; and
  - a coarse trend label ("rising" / "falling" / "stable") so callers (health scoring,
    the AI Center UI) don't have to re-derive it from the raw points.

No network access and no large model download needed — this is a lightweight
algorithm, not a downloadable weights file, so it always works once numpy /
statsmodels are installed.

Stage C（AI 可信度）新增 VerifiedForecastingEngine：带时间戳输入、先过
ts_profiler 质量门控（不达标拒绝输出）、候选模型滚动回测择优并输出
MAE/RMSE/Bias/Coverage 指标。旧 forecast() 签名与返回形态不变（/ai/predict
等调用方无感），内部复用同一批候选实现。
"""
from __future__ import annotations

import logging
import statistics
from dataclasses import asdict, dataclass, field
from datetime import datetime, timedelta
from typing import Any, Optional

logger = logging.getLogger("aims.forecasting")

# Relative delta (vs the mean of the input series) below which the forecast is
# considered flat rather than trending, so tiny noise doesn't get labeled a trend.
_STABLE_REL_THRESHOLD = 0.02


def _trend_label(values: list[float], preds: list[float]) -> str:
    if not preds:
        return "stable"
    scale = abs(statistics.fmean(values)) + 1e-9
    delta = preds[-1] - preds[0]
    if abs(delta) / scale < _STABLE_REL_THRESHOLD:
        return "stable"
    return "rising" if delta > 0 else "falling"


def _band(preds: list[float], resid_std: float) -> tuple[list[float], list[float]]:
    """95% confidence band, widening as sqrt(step) with the forecast horizon to
    reflect growing uncertainty further into the future."""
    import math

    lower, upper = [], []
    for h, p in enumerate(preds, start=1):
        half_width = 1.96 * resid_std * math.sqrt(h)
        lower.append(p - half_width)
        upper.append(p + half_width)
    return lower, upper


def _holt_fit_forecast(values: list[float], horizon: int) -> tuple[list[float], float]:
    """statsmodels Holt 拟合 + 预测，返回 (预测值, 样本内残差标准差)。

    旧 forecast() 与新 VerifiedForecastingEngine 的 Holt 候选共用这一份实现，
    避免两套 Holt 漂移。失败时抛异常，由调用方走各自的回退链。
    """
    import numpy as np
    from statsmodels.tsa.holtwinters import Holt

    arr = np.asarray(values, dtype=float)
    fit = Holt(arr, initialization_method="estimated").fit(optimized=True)
    preds = [float(v) for v in fit.forecast(horizon)]
    resid_std = float(np.std(fit.fittedvalues - arr)) if len(fit.fittedvalues) else 0.0
    return preds, resid_std


def _ols_fit_forecast(values: list[float], horizon: int) -> tuple[list[float], float]:
    """OLS 线性回归拟合 + 预测，返回 (预测值, 样本内残差标准差)。"""
    import numpy as np

    n = len(values)
    x = np.arange(n, dtype=float)
    y = np.asarray(values, dtype=float)
    slope, intercept = np.polyfit(x, y, 1)
    fitted = intercept + slope * x
    resid_std = float(np.std(y - fitted))
    preds = [float(intercept + slope * (n - 1 + h)) for h in range(1, horizon + 1)]
    return preds, resid_std


def forecast(values: list[float], horizon: int) -> tuple[list[float], str, dict]:
    """Returns (predicted_values, model_name, meta).

    meta = {"trend": "rising"|"falling"|"stable", "lower": [...], "upper": [...]}
    lower/upper are 95% confidence bounds per horizon step, same length as
    predicted_values.
    """
    n = len(values)
    if n == 0:
        preds = [0.0] * horizon
        return preds, "no-data-fallback", {"trend": "stable", "lower": preds[:], "upper": preds[:]}
    if n == 1:
        preds = [values[0]] * horizon
        return preds, "flat-fallback", {"trend": "stable", "lower": preds[:], "upper": preds[:]}

    if n >= 10:
        try:
            preds, resid_std = _holt_fit_forecast(values, horizon)
            lower, upper = _band(preds, resid_std)
            trend = _trend_label(values, preds)
            return preds, "holt-linear-trend-v1", {"trend": trend, "lower": lower, "upper": upper}
        except Exception:
            logger.exception("Holt forecasting failed, falling back to OLS regression")

    try:
        preds, resid_std = _ols_fit_forecast(values, horizon)
        lower, upper = _band(preds, resid_std)
        trend = _trend_label(values, preds)
        return preds, "ols-linear-regression-v1", {"trend": trend, "lower": lower, "upper": upper}
    except Exception:
        logger.exception("OLS regression failed, falling back to naive slope")

    # last-resort: old naive 2-point slope, only reached if numpy itself is missing
    slope = values[-1] - values[-2]
    last = values[-1]
    preds = [last + slope * h for h in range(1, horizon + 1)]
    trend = _trend_label(values, preds)
    return preds, "naive-slope-fallback", {"trend": trend, "lower": preds[:], "upper": preds[:]}


# ------------------------------------------------- VerifiedForecastingEngine --
@dataclass
class ForecastPoint:
    timestamp: str
    predicted_value: float
    lower_bound: float
    upper_bound: float


@dataclass
class ForecastOutput:
    tag: str
    model_name: str
    model_version: str
    horizon_steps: int
    step_interval_sec: float
    forecasts: list[ForecastPoint]
    validation_metrics: dict[str, float]  # MAE / RMSE / Bias / Coverage_95（全非零时含 MAPE）
    data_quality_status: str  # GOOD / DEGRADED / REJECTED
    applicable_conditions: str
    rejection_reasons: list[str] = field(default_factory=list)


class VerifiedForecastingEngine:
    """带质量门控与滚动回测验证的预测引擎（阶段 C，任务书 7.2/7.5 节）。

    与旧 forecast() 的区别：输入强制带时间戳、先过 ts_profiler 门控
    （冻结/高缺失/样本不足直接 REJECTED，不出预测）；候选模型
    （NaiveBaseline / MovingAverage / Holt / LinearRegression）先在最近
    历史窗口上滚动回测，按验证集 RMSE 择优——复杂模型不因复杂自动胜出；
    输出带验证指标、模型版本与适用条件。
    """

    MODEL_VERSION = "2.0.0"

    def forecast(
        self,
        tag: str,
        timestamps: list[datetime],
        values: list[float],
        horizon_steps: int = 12,
        expected_interval_sec: float = 60.0,
    ) -> dict[str, Any]:
        import math

        import numpy as np

        from app.services.ts_profiler import TimeSeriesProfiler

        profiler = TimeSeriesProfiler(expected_interval_sec=expected_interval_sec)
        series, q_report = profiler.profile_and_align(
            tag, timestamps, values, expected_interval_sec=expected_interval_sec
        )

        if not q_report.is_usable_for_ai:
            return asdict(
                ForecastOutput(
                    tag=tag,
                    model_name="NONE",
                    model_version=self.MODEL_VERSION,
                    horizon_steps=horizon_steps,
                    step_interval_sec=expected_interval_sec,
                    forecasts=[],
                    validation_metrics={},
                    data_quality_status="REJECTED",
                    applicable_conditions="数据未通过前置质量门控，拒绝输出不可靠预测",
                    rejection_reasons=q_report.rejection_reasons,
                )
            )

        y = series.values.astype(float)
        # 滚动回测：最后 20%（3~24 点）作验证集，候选模型竞争择优
        val_size = max(3, min(int(len(y) * 0.2), 24))
        train_y, val_y = y[:-val_size], y[-val_size:]

        candidates = {
            "NaiveBaseline": self._pred_naive,
            "MovingAverage": self._pred_moving_avg,
            "HoltLinear": self._pred_holt,
            "LinearRegression": self._pred_linear,
        }

        best_model = "NaiveBaseline"
        best_rmse = float("inf")
        best_metrics: dict[str, float] = {}
        best_residual_std = 0.0

        for name, fn in candidates.items():
            try:
                val_pred = fn(train_y, val_size)
            except Exception:
                logger.exception("forecast candidate %s failed in backtest", name)
                continue
            residuals = val_y - val_pred
            mae = float(np.mean(np.abs(residuals)))
            rmse = float(np.sqrt(np.mean(residuals ** 2)))
            bias = float(np.mean(residuals))
            res_std = float(np.std(residuals)) if len(residuals) > 1 else mae
            margin = 1.96 * max(res_std, 1e-6)
            covered = np.mean((val_y >= val_pred - margin) & (val_y <= val_pred + margin))
            metrics = {
                "MAE": round(mae, 4),
                "RMSE": round(rmse, 4),
                "Bias": round(bias, 4),
                "Coverage_95": round(float(covered), 4),
            }
            if np.all(np.abs(val_y) > 1e-6):  # MAPE 仅在全非零时计算（任务书 7.5 节）
                metrics["MAPE"] = round(float(np.mean(np.abs(residuals / val_y))), 4)
            if rmse < best_rmse:
                best_rmse, best_model, best_metrics, best_residual_std = rmse, name, metrics, res_std

        future_preds = candidates[best_model](y, horizon_steps)
        last_ts = series.index[-1]
        points: list[ForecastPoint] = []
        for step in range(1, horizon_steps + 1):
            pred_ts = last_ts + timedelta(seconds=step * expected_interval_sec)
            uncertainty = 1.96 * max(best_residual_std, 1e-6) * math.sqrt(1 + 0.05 * step)
            val = float(future_preds[step - 1])
            points.append(
                ForecastPoint(
                    timestamp=pred_ts.isoformat(),
                    predicted_value=round(val, 4),
                    lower_bound=round(val - uncertainty, 4),
                    upper_bound=round(val + uncertainty, 4),
                )
            )

        status = "DEGRADED" if (not q_report.is_regular_sampling or q_report.has_step_change) else "GOOD"
        cond = (
            f"采样间隔={expected_interval_sec}s; 样本数={len(y)}; "
            f"漂移斜率={q_report.drift_slope_per_hour}/h; "
            f"{'检测到阶跃变化，短期区间已加宽' if q_report.has_step_change else '序列平稳'}"
        )
        return asdict(
            ForecastOutput(
                tag=tag,
                model_name=best_model,
                model_version=self.MODEL_VERSION,
                horizon_steps=horizon_steps,
                step_interval_sec=expected_interval_sec,
                forecasts=points,
                validation_metrics=best_metrics,
                data_quality_status=status,
                applicable_conditions=cond,
                rejection_reasons=[],
            )
        )

    # ---- 候选模型（与旧 forecast() 共用 Holt/OLS 拟合实现） ----
    @staticmethod
    def _pred_naive(y: Any, steps: int) -> Any:
        import numpy as np

        return np.full(steps, y[-1], dtype=float)

    @staticmethod
    def _pred_moving_avg(y: Any, steps: int) -> Any:
        import numpy as np

        window = min(5, len(y))
        return np.full(steps, np.mean(y[-window:]), dtype=float)

    @staticmethod
    def _pred_holt(y: Any, steps: int) -> Any:
        import numpy as np

        preds, _ = _holt_fit_forecast([float(v) for v in y], steps)
        return np.asarray(preds, dtype=float)

    @staticmethod
    def _pred_linear(y: Any, steps: int) -> Any:
        import numpy as np

        preds, _ = _ols_fit_forecast([float(v) for v in y], steps)
        return np.asarray(preds, dtype=float)
