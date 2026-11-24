"""A real, trained anomaly-detection model backing up the diagnosis rule pack.

The diagnosis rule pack (cores/ai/diagnosis_rules.json) is keyword matching, not a
model — and turning it into a genuine supervised classifier would need labeled fault
data (symptom -> confirmed root cause) that this system doesn't collect anywhere yet.

What CAN be trained without labels: an IsolationForest fitted directly on a device's
own measurement history for a component, which learns what "normal" looks like for
THAT device and flags statistically unusual recent readings. This is a real,
persisted (joblib) scikit-learn model — not a config file — and its verdict is
blended into the rule pack's diagnosis/confidence rather than replacing it.
"""
from __future__ import annotations

import logging
from dataclasses import asdict, dataclass, field
from datetime import datetime, timezone
from pathlib import Path
from typing import Any, Optional

logger = logging.getLogger("aims.anomaly")

MIN_TRAINING_POINTS = 20


def _model_path(device_id: int, component_name: str) -> Path:
    from app.core.config import settings

    safe = "".join(c if c.isalnum() else "_" for c in (component_name or "unknown"))
    d = settings.models_dir_path / "diagnosis"
    d.mkdir(parents=True, exist_ok=True)
    return d / f"device{device_id}_{safe}.joblib"


def is_trained(device_id: int, component_name: str) -> bool:
    return _model_path(device_id, component_name).is_file()


def train(device_id: int, component_name: str, values: list[float]) -> Optional[dict]:
    """Fit and persist an IsolationForest on this device+component's own history."""
    if len(values) < MIN_TRAINING_POINTS:
        return None
    try:
        import numpy as np
        import joblib
        from sklearn.ensemble import IsolationForest

        X = np.asarray(values, dtype=float).reshape(-1, 1)
        model = IsolationForest(n_estimators=150, contamination="auto", random_state=42)
        model.fit(X)
        path = _model_path(device_id, component_name)
        joblib.dump(model, path)
        logger.info("Trained anomaly model for device=%s component=%s on %d points", device_id, component_name, len(values))
        return {"trained_on": len(values), "path": str(path)}
    except Exception:
        logger.exception("Failed to train anomaly model for device=%s component=%s", device_id, component_name)
        return None


def score(device_id: int, component_name: str, recent_values: list[float]) -> Optional[dict]:
    """Returns anomaly severity for recent_values against the trained model for this
    device+component, or None if no model has been trained yet / scoring failed."""
    path = _model_path(device_id, component_name)
    if not path.is_file() or not recent_values:
        return None
    try:
        import numpy as np
        import joblib

        model = joblib.load(path)
        X = np.asarray(recent_values, dtype=float).reshape(-1, 1)
        preds = model.predict(X)  # -1 = anomaly, 1 = normal
        anomaly_ratio = float((preds == -1).mean())
        return {
            "anomaly_ratio": round(anomaly_ratio, 3),
            "is_anomaly": anomaly_ratio > 0.3,
            "n_points": len(recent_values),
        }
    except Exception:
        logger.exception("Failed to score anomaly for device=%s component=%s", device_id, component_name)
        return None


# ------------------------------------------- MultiLayerAnomalyDetector ------
@dataclass
class OperatingContext:
    """第四层：设备工况与事件上下文。quality 取 data_quality 的质量值
    （calibrating / maintenance 时抑制，口径与 EXCLUDED_FROM_ALARMS 一致）。"""

    device_status: str = "RUNNING"  # RUNNING / STANDBY / CALIBRATING / MAINTENANCE
    is_calibrating: bool = False
    in_maintenance_window: bool = False
    valve_switching: bool = False
    quality: Optional[str] = None  # data_quality 质量值，如 "calibrating" / "maintenance"
    ambient_temp: Optional[float] = None
    sample_pressure: Optional[float] = None
    sample_flow: Optional[float] = None


@dataclass
class AnomalyFinding:
    layer: str  # L1_RULE / L2_STATISTICAL / L3_MULTIVARIATE
    anomaly_type: str  # DATA_FROZEN / HIGH_LIMIT_EXCEEDED / ... / CUSUM_SHIFT / ISOLATION_FOREST
    severity: str  # LOW / MEDIUM / HIGH / CRITICAL
    score: float
    evidence_summary: str
    triggered_at: str


@dataclass
class AnomalyDetectionOutput:
    tag: str
    is_anomalous: bool
    suppressed_by_context: bool
    suppression_reason: Optional[str]
    findings: list[AnomalyFinding] = field(default_factory=list)
    quality_status: str = "GOOD"


class MultiLayerAnomalyDetector:
    """四层工业异常检测流水线（阶段 C，任务书 7.3 节）。

    L1 规则（冻结/上下限/变化率）→ L2 统计过程（Robust Z-Score / EWMA /
    CUSUM）→ L3 多变量（已训练 IsolationForest 打分 + 相关性失耦启发式）
    → L4 工况抑制（标定/维护窗口/阀切换时 findings 标记 suppressed）。

    与底稿的适配差异：
    - CUSUM 为真实实现（双侧累积和，参考期取序列前半段为受控期，k=0.5σ、
      h=5σ），底稿只有 Robust Z 与 EWMA 两项。
    - L3 的 IsolationForest 复用本模块已有的 train/score 持久化模型（按
      device+component），不是新训一套；相关性失耦是启发式规则，证据文案
      中明示，不冒充 PCA/马氏距离。
    - L4 抑制优先复用 alarm_suppression.check_suppression（屏蔽+检修窗口，
      传入 db/device 时生效），其次用 context 标志与 data_quality 质量值。
    - L2 统计量以序列前半段为参考（受控期）估计中心与离散度，底稿用
      「除最后一点外全部」会把已漂移段也算进基准、钝化检出。
    """

    def detect(
        self,
        tag: str,
        timestamps: list[datetime],
        values: list[float],
        context: Optional[OperatingContext] = None,
        limits: Optional[dict[str, float]] = None,
        correlated_series: Optional[dict[str, list[float]]] = None,
        *,
        device_id: Optional[int] = None,
        component_name: Optional[str] = None,
        db: Any = None,
        device: Any = None,
        rule: Any = None,
        expected_interval_sec: float = 60.0,
    ) -> dict[str, Any]:
        import numpy as np

        from app.services.ts_profiler import TimeSeriesProfiler

        context = context or OperatingContext()
        limits = limits or {}
        profiler = TimeSeriesProfiler(expected_interval_sec=expected_interval_sec)
        series, q_report = profiler.profile_and_align(
            tag, timestamps, values, expected_interval_sec=expected_interval_sec
        )
        findings: list[AnomalyFinding] = []
        now_iso = timestamps[-1].isoformat() if timestamps else datetime.now(timezone.utc).isoformat()

        # ---------------- L1：物理与工艺规则 ----------------
        if q_report.is_frozen:
            findings.append(
                AnomalyFinding(
                    layer="L1_RULE",
                    anomaly_type="DATA_FROZEN",
                    severity="HIGH",
                    score=0.95,
                    evidence_summary=f"测点 {tag} 连续冻结约 {q_report.frozen_duration_sec:.0f}s，疑似分析仪死机或变送器保持",
                    triggered_at=now_iso,
                )
            )
        if len(series) > 0:
            latest_val = float(series.iloc[-1])
            if "high_limit" in limits and latest_val > limits["high_limit"]:
                findings.append(
                    AnomalyFinding(
                        layer="L1_RULE",
                        anomaly_type="HIGH_LIMIT_EXCEEDED",
                        severity="CRITICAL",
                        score=1.0,
                        evidence_summary=f"当前值 {latest_val:.3f} 超过高限 {limits['high_limit']}",
                        triggered_at=now_iso,
                    )
                )
            if "low_limit" in limits and latest_val < limits["low_limit"]:
                findings.append(
                    AnomalyFinding(
                        layer="L1_RULE",
                        anomaly_type="LOW_LIMIT_EXCEEDED",
                        severity="HIGH",
                        score=0.90,
                        evidence_summary=f"当前值 {latest_val:.3f} 低于低限 {limits['low_limit']}",
                        triggered_at=now_iso,
                    )
                )
            if len(series) >= 2 and "max_roc" in limits:
                roc = abs(float(series.iloc[-1] - series.iloc[-2]))
                if roc > limits["max_roc"]:
                    findings.append(
                        AnomalyFinding(
                            layer="L1_RULE",
                            anomaly_type="RATE_OF_CHANGE_SPIKE",
                            severity="HIGH",
                            score=0.88,
                            evidence_summary=f"单周期变化率 {roc:.3f} 超过允许突变阈值 {limits['max_roc']}",
                            triggered_at=now_iso,
                        )
                    )

        # ---------------- L2：统计过程（Robust Z / EWMA / CUSUM） ----------------
        if len(series) >= 15 and not q_report.is_frozen:
            arr = series.values.astype(float)
            latest = float(arr[-1])
            # Robust Z-Score：以除最后一点外的历史为基准（底稿口径）
            baseline = arr[:-1]
            med = float(np.median(baseline))
            mad = float(np.median(np.abs(baseline - med))) or 1e-6
            robust_z = abs(latest - med) / (1.4826 * mad)
            if robust_z > 4.0:
                findings.append(
                    AnomalyFinding(
                        layer="L2_STATISTICAL",
                        anomaly_type="ROBUST_Z_OUTLIER",
                        severity="MEDIUM" if robust_z < 6.0 else "HIGH",
                        score=round(min(robust_z / 10.0, 0.99), 3),
                        evidence_summary=f"Robust Z-Score={robust_z:.2f} (当前={latest:.3f}, 历史中位数={med:.3f})",
                        triggered_at=now_iso,
                    )
                )

            # EWMA / CUSUM 共用参考期（序列前半段，视为受控期）
            ref = arr[: max(10, len(arr) // 2)]
            ref_med = float(np.median(ref))
            ref_mad = float(np.median(np.abs(ref - ref_med))) or 1e-6
            sigma = 1.4826 * ref_mad

            ewma_last = float(series.ewm(span=10).mean().iloc[-1])
            ewma_dev = abs(ewma_last - ref_med)
            if ewma_dev > 2.5 * sigma:
                findings.append(
                    AnomalyFinding(
                        layer="L2_STATISTICAL",
                        anomaly_type="EWMA_DRIFT",
                        severity="MEDIUM",
                        score=round(min(ewma_dev / (4.0 * sigma), 0.95), 3),
                        evidence_summary=f"EWMA平滑均值({ewma_last:.3f})相对参考期基准({ref_med:.3f})发生持续漂移",
                        triggered_at=now_iso,
                    )
                )

            cusum = self._cusum(arr, mu=ref_med, sigma=sigma)
            if cusum is not None:
                direction, stat, at = cusum
                findings.append(
                    AnomalyFinding(
                        layer="L2_STATISTICAL",
                        anomaly_type="CUSUM_SHIFT",
                        severity="MEDIUM" if stat < 8.0 else "HIGH",
                        score=round(min(stat / 10.0, 0.95), 3),
                        evidence_summary=(
                            f"CUSUM 累积和检出{direction}均值偏移（S={stat:.2f}σ，触发于第 {at} 个采样点，"
                            f"参考期中位数={ref_med:.3f}，k=0.5σ，h=5σ）"
                        ),
                        triggered_at=now_iso,
                    )
                )

        # ---------------- L3：多变量（IsolationForest + 相关性失耦启发式） ----------------
        if device_id is not None and component_name and len(series) > 0:
            res = score(device_id, component_name, [float(v) for v in series.values])
            if res and res.get("is_anomaly"):
                findings.append(
                    AnomalyFinding(
                        layer="L3_MULTIVARIATE",
                        anomaly_type="ISOLATION_FOREST",
                        severity="MEDIUM" if res["anomaly_ratio"] < 0.6 else "HIGH",
                        score=round(float(res["anomaly_ratio"]), 3),
                        evidence_summary=(
                            f"已训练 IsolationForest 判定近 {res['n_points']} 点中 "
                            f"{res['anomaly_ratio'] * 100:.0f}% 为统计异常（该设备+组分历史模型）"
                        ),
                        triggered_at=now_iso,
                    )
                )

        if correlated_series and len(series) >= 20:
            y = series.values.astype(float)[-20:]
            for co_tag, co_vals in correlated_series.items():
                if len(co_vals) < 20:
                    continue
                x = np.asarray(co_vals[-20:], dtype=float)
                if np.std(x) > 1e-6 and np.std(y) > 1e-6:
                    corr = float(np.corrcoef(x, y)[0, 1])
                    if abs(corr) < 0.15 and context.sample_flow is not None and context.sample_flow < 0.2:
                        findings.append(
                            AnomalyFinding(
                                layer="L3_MULTIVARIATE",
                                anomaly_type="FLOW_CONCENTRATION_DECOUPLE",
                                severity="HIGH",
                                score=0.89,
                                evidence_summary=(
                                    f"样气流量过低({context.sample_flow})且与测点 {co_tag} 相关性失耦(r={corr:.2f})"
                                    "（启发式规则，非 PCA/马氏距离），疑似气路堵塞或旁通泄漏"
                                ),
                                triggered_at=now_iso,
                            )
                        )

        # ---------------- L4：工况与维护/标定事件抑制 ----------------
        suppressed, suppression_reason = self._check_suppression(context, db=db, device=device, rule=rule, tag=tag)

        return asdict(
            AnomalyDetectionOutput(
                tag=tag,
                is_anomalous=len(findings) > 0 and not suppressed,
                suppressed_by_context=suppressed,
                suppression_reason=suppression_reason,
                findings=findings,
                quality_status="GOOD" if q_report.is_usable_for_ai else "DEGRADED",
            )
        )

    @staticmethod
    def _cusum(arr: Any, *, mu: float, sigma: float, k_sigma: float = 0.5, h_sigma: float = 5.0):
        """双侧 CUSUM：S+ = max(0, S+ + (x-μ-k))，S- = min(0, S- + (x-μ+k))。

        k = k_sigma·σ（容许偏移），h = h_sigma·σ（判决门限）。任一侧 |S| 超过
        h 即检出均值偏移。返回 (方向, |S|/σ, 触发点序号) 或 None。
        """
        import numpy as np

        k = k_sigma * sigma
        h = h_sigma * sigma
        s_pos = 0.0
        s_neg = 0.0
        for i, x in enumerate(np.asarray(arr, dtype=float)):
            s_pos = max(0.0, s_pos + (float(x) - mu - k))
            s_neg = min(0.0, s_neg + (float(x) - mu + k))
            if s_pos > h:
                return ("上行", s_pos / sigma, i)
            if s_neg < -h:
                return ("下行", abs(s_neg) / sigma, i)
        return None

    @staticmethod
    def _check_suppression(
        context: OperatingContext, *, db: Any = None, device: Any = None, rule: Any = None, tag: str = ""
    ) -> tuple[bool, Optional[str]]:
        # 1) 复用现有报警抑制（屏蔽 + 检修窗口）：传入 db/device 时优先
        if db is not None and device is not None:
            try:
                from app.services.alarm_suppression import check_suppression

                reason = check_suppression(db, device=device, component_name=tag, rule=rule)
                if reason:
                    return True, f"报警抑制命中：{reason}"
            except Exception:
                logger.exception("alarm_suppression check failed in anomaly detector")
        # 2) data_quality 质量值口径（标定/维护中不参与报警判定）
        if context.quality in ("calibrating", "maintenance"):
            return True, f"数据质量为 {context.quality}（标定/维护中），异常告警已抑制"
        # 3) 工况标志
        if context.is_calibrating or context.device_status == "CALIBRATING":
            return True, "设备当前处于标定（Calibration）状态，标气通入引起的阶跃/越限已自动抑制"
        if context.in_maintenance_window or context.device_status == "MAINTENANCE":
            return True, "设备处于已批准的维护窗口期（Maintenance Window），异常告警已降级抑制"
        if context.valve_switching:
            return True, "检测到多流路切换阀动作瞬态，暂缓触发异常报警"
        return False, None
