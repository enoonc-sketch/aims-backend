"""阶段 C（AI 可信度体系）新增覆盖：

- ts_profiler 门控：冻结拒绝、阶跃检出、缺失率、乱序去重
- VerifiedForecastingEngine：冻结序列 REJECTED、趋势序列回测选出非 Naive 且指标齐全
- MultiLayerAnomalyDetector：EWMA/CUSUM 对缓慢漂移报警、维护窗口抑制（标志 + DB 窗口）
- DiagnosisResult 契约：无证据被拒、证据分类组装、确认/修正/驳回写回
- 工单守卫：无依据诊断只落库不建工单
- tools/eval_ai_models 指标公式
"""
import importlib.util
import math
from datetime import datetime, timedelta, timezone
from pathlib import Path

import pytest
from pydantic import ValidationError

from app.schemas.ai import DiagnosisResultSchema
from app.services.anomaly import MultiLayerAnomalyDetector, OperatingContext
from app.services.forecasting import VerifiedForecastingEngine, forecast
from app.services.ts_profiler import TimeSeriesProfiler

API = "/api/v1"
BASE = datetime(2026, 1, 1, tzinfo=timezone.utc)


def _ts(n, step_sec=60):
    return [BASE + timedelta(seconds=step_sec * i) for i in range(n)]


def _drift_series():
    """前半段受控（10.0/10.2 交替），后半段缓慢上漂。"""
    ref = [10.0 if i % 2 == 0 else 10.2 for i in range(25)]
    drift = [10.3 + 0.12 * i for i in range(25)]
    return ref + drift


# ------------------------------------------------------------------ profiler
def test_profiler_rejects_frozen_series():
    profiler = TimeSeriesProfiler(expected_interval_sec=60)
    series, report = profiler.profile_and_align("T1", _ts(30), [5.0] * 30)
    assert report.is_frozen is True
    assert report.is_usable_for_ai is False
    assert any("冻结" in r for r in report.rejection_reasons)
    assert report.frozen_duration_sec >= 29 * 60


def test_profiler_zero_run_is_not_frozen():
    # 与 data_quality 同口径：连续零值不算冻结（组分不存在）
    profiler = TimeSeriesProfiler(expected_interval_sec=60)
    _series, report = profiler.profile_and_align("T1", _ts(30), [0.0] * 30)
    assert report.is_frozen is False


def test_profiler_detects_step_change():
    values = [10.0 + (0.1 if i % 2 else -0.1) for i in range(20)] + [
        20.0 + (0.1 if i % 2 else -0.1) for i in range(20)
    ]
    _series, report = TimeSeriesProfiler().profile_and_align("T1", _ts(40), values)
    assert report.has_step_change is True
    assert report.step_change_indices


def test_profiler_missing_ratio_and_dedup_sort():
    ts = _ts(20)
    values = [float(i) for i in range(20)]
    # 制造大缺口：去掉中间 10 个点（重采样后缺失率应 > 25% 并被拒绝）
    keep = list(range(5)) + list(range(15, 20))
    ts_gap = [ts[i] for i in keep]
    val_gap = [values[i] for i in keep]
    _s, report = TimeSeriesProfiler().profile_and_align("T1", ts_gap, val_gap)
    assert report.missing_ratio > 0.25
    assert report.is_usable_for_ai is False

    # 乱序 + 重复时间戳：去重排序后样本数正确
    ts_messy = list(reversed(ts)) + [ts[3]]
    val_messy = list(reversed(values)) + [999.0]
    series, report2 = TimeSeriesProfiler().profile_and_align("T1", ts_messy, val_messy)
    assert len(series) == 20
    assert series.index.is_monotonic_increasing
    assert float(series.iloc[3]) == 999.0  # 重复时间戳保留最后一条


def test_profiler_rejects_too_few_points():
    _s, report = TimeSeriesProfiler().profile_and_align("T1", _ts(3), [1.0, 2.0, 3.0])
    assert report.is_usable_for_ai is False


# ---------------------------------------------------------------- forecasting
def test_verified_forecast_rejects_frozen():
    out = VerifiedForecastingEngine().forecast("T1", _ts(30), [5.0] * 30, horizon_steps=6)
    assert out["data_quality_status"] == "REJECTED"
    assert out["forecasts"] == []
    assert out["model_name"] == "NONE"
    assert out["rejection_reasons"]


def test_verified_forecast_backtest_picks_non_naive_on_trend():
    values = [10.0 + 0.5 * i + 0.05 * math.sin(i) for i in range(60)]
    out = VerifiedForecastingEngine().forecast("T1", _ts(60), values, horizon_steps=6)
    assert out["data_quality_status"] in ("GOOD", "DEGRADED")
    assert out["model_name"] != "NaiveBaseline"
    metrics = out["validation_metrics"]
    for key in ("MAE", "RMSE", "Bias", "Coverage_95", "MAPE"):
        assert key in metrics, metrics
    assert len(out["forecasts"]) == 6
    for p in out["forecasts"]:
        assert p["lower_bound"] <= p["predicted_value"] <= p["upper_bound"]
    assert out["model_version"] == VerifiedForecastingEngine.MODEL_VERSION


def test_legacy_forecast_signature_unchanged():
    preds, model_name, meta = forecast([float(i) for i in range(20)], 5)
    assert len(preds) == 5
    assert model_name in ("holt-linear-trend-v1", "ols-linear-regression-v1")
    assert set(meta) == {"trend", "lower", "upper"}
    assert len(meta["lower"]) == len(meta["upper"]) == 5
    preds0, name0, _ = forecast([], 3)
    assert preds0 == [0.0] * 3 and name0 == "no-data-fallback"


# -------------------------------------------------------------------- anomaly
def test_multilayer_detects_slow_drift_ewma_and_cusum():
    out = MultiLayerAnomalyDetector().detect("T1", _ts(50), _drift_series(), OperatingContext())
    types = {f["anomaly_type"] for f in out["findings"]}
    assert "EWMA_DRIFT" in types or "CUSUM_SHIFT" in types, out["findings"]
    assert out["is_anomalous"] is True
    assert out["suppressed_by_context"] is False


def test_multilayer_cusum_real_implementation():
    import numpy as np

    arr = np.array([10.0] * 20 + [10.0 + 0.3 * i for i in range(1, 21)])
    hit = MultiLayerAnomalyDetector._cusum(arr, mu=10.0, sigma=0.2)
    assert hit is not None
    direction, stat, at = hit
    assert direction == "上行" and stat > 5.0 and at >= 20
    # 平稳序列不触发
    assert MultiLayerAnomalyDetector._cusum(np.array([10.0, 10.1] * 20), mu=10.05, sigma=0.2) is None


def test_multilayer_suppressed_by_context_flag():
    ctx = OperatingContext(in_maintenance_window=True)
    out = MultiLayerAnomalyDetector().detect("T1", _ts(50), _drift_series(), ctx)
    assert out["findings"]  # 检出照常记录
    assert out["suppressed_by_context"] is True
    assert out["is_anomalous"] is False
    assert "维护窗口" in out["suppression_reason"]


def test_multilayer_suppressed_by_db_maintenance_window(client, db_session):
    from app.models.alarm import MaintenanceWindow
    from app.models.device import Device

    device = client.post(f"{API}/devices", json={"device_code": "C-ANOM-1", "name": "C-ANOM-1"}).json()
    now = datetime.now(timezone.utc)
    db_session.add(
        MaintenanceWindow(
            device_id=device["id"],
            starts_at=now - timedelta(hours=1),
            ends_at=now + timedelta(hours=1),
            reason="计划检修",
        )
    )
    db_session.flush()
    dev = db_session.get(Device, device["id"])
    out = MultiLayerAnomalyDetector().detect(
        "Methane", _ts(50), _drift_series(), OperatingContext(), db=db_session, device=dev, rule=None
    )
    assert out["suppressed_by_context"] is True
    assert "检修窗口" in out["suppression_reason"]
    assert out["is_anomalous"] is False


def test_multilayer_frozen_l1_and_l2_skipped():
    out = MultiLayerAnomalyDetector().detect("T1", _ts(30), [5.0] * 30, OperatingContext())
    types = {f["anomaly_type"] for f in out["findings"]}
    assert "DATA_FROZEN" in types
    assert not any(f["layer"] == "L2_STATISTICAL" for f in out["findings"])


# ---------------------------------------------------------- DiagnosisResult
def _result_payload(**over):
    base = {
        "diagnosis_id": "1",
        "device_id": 1,
        "device_name": "Analyzer-1",
        "tag": "Methane",
        "diagnosed_at": BASE,
        "anomaly_category": "drift",
        "severity": "WARNING",
        "probable_causes": ["检测器漂移"],
        "evidences": [
            {
                "source_type": "RULE_MATCH",
                "reference_id": "rule_1",
                "description": "规则命中",
            }
        ],
        "recommended_steps": ["检查标气"],
        "confidence": 0.8,
        "model_version": "unknown",
    }
    base.update(over)
    return base


def test_diagnosis_result_schema_rejects_empty_evidences():
    with pytest.raises(ValidationError):
        DiagnosisResultSchema(**_result_payload(evidences=[]))
    ok = DiagnosisResultSchema(**_result_payload())
    assert ok.confirm_status.value == "PENDING_REVIEW"


def _make_diagnosis(db_session, client, evidence):
    from app.models.ai import AIDiagnosis

    device = client.post(f"{API}/devices", json={"device_code": "C-DIAG-1", "name": "C-DIAG-1 分析仪"}).json()
    row = AIDiagnosis(
        device_id=device["id"],
        component_name="Methane",
        symptom="drift",
        diagnosis="检测器漂移",
        confidence=0.8,
        recommendation="1) 检查标气\n2) 重新标定",
        source="manual",
        evidence=evidence,
        model_version="unknown",
        rule_pack_version="unknown",
    )
    db_session.add(row)
    db_session.flush()
    return device, row


def test_diagnosis_result_assembly_classifies_evidence(client, db_session):
    evidence = {
        "alarm_type": "process",
        "rule_id": "rule_drift_1",
        "window_hours": 24,
        "points": 12,
        "bad_excluded": 1,
        "quality_excluded": 0,
        "anomaly": {"is_anomaly": True, "anomaly_ratio": 0.5},
        "knowledge": [
            {"document_id": 1, "document_title": "手册", "chunk_id": 7, "score": 0.9, "excerpt": "漂移先查标气"}
        ],
        "rag_trace_id": "rag_test123",
        "sop": {"id": 3, "title": "标定规程", "sop_type": "Calibration", "version": "1.0"},
    }
    _device, row = _make_diagnosis(db_session, client, evidence)
    r = client.get(f"{API}/ai/diagnoses/{row.id}/result")
    assert r.status_code == 200, r.text
    body = r.json()
    types = {e["source_type"] for e in body["evidences"]}
    assert types == {"RAW_MEASUREMENT", "STATISTICAL_METRIC", "RULE_MATCH", "KNOWLEDGE_BASE"}
    assert body["rag_trace_id"] == "rag_test123"
    assert body["related_knowledge_refs"] == ["chunk_7"]
    assert body["device_name"] == "C-DIAG-1 分析仪"
    assert body["confirm_status"] == "PENDING_REVIEW"
    assert len(body["recommended_steps"]) == 2


def test_diagnosis_confirm_modify_reject_writeback(client, db_session):
    from app.models.ai import AIDiagnosisFeedback
    from sqlalchemy import select

    _device, row = _make_diagnosis(db_session, client, {"points": 5, "rule_id": "r1", "knowledge": []})

    # MODIFIED 不给根因 -> 422
    r = client.post(f"{API}/ai/diagnoses/{row.id}/confirm", json={"confirm_status": "MODIFIED"})
    assert r.status_code == 422

    # CONFIRMED 写回 + verdict=correct
    r = client.post(
        f"{API}/ai/diagnoses/{row.id}/confirm",
        json={"confirm_status": "CONFIRMED", "repair_verification_result": "标定后读数恢复正常"},
    )
    assert r.status_code == 200, r.text
    body = r.json()
    assert body["confirm_status"] == "CONFIRMED"
    assert body["confirmed_by"] == "test-fixture-user"
    assert body["repair_verification_result"] == "标定后读数恢复正常"
    fb = db_session.scalar(select(AIDiagnosisFeedback).where(AIDiagnosisFeedback.diagnosis_id == row.id))
    assert fb is not None and fb.verdict == "correct"

    # REJECTED 写回 + verdict 更新为 incorrect
    r = client.post(f"{API}/ai/diagnoses/{row.id}/confirm", json={"confirm_status": "REJECTED"})
    assert r.status_code == 200
    assert r.json()["confirm_status"] == "REJECTED"
    db_session.refresh(fb)
    assert fb.verdict == "incorrect"


def test_work_order_guard_skips_ungrounded_diagnosis(client, db_session, monkeypatch):
    """无测量/规则/知识库依据的诊断：只落库不建工单，原因写回 evidence。

    注：现行规则包对任意症状几乎总有一条通配符规则命中（rule_id 非空），
    build_draft 实际很少产出零依据诊断；这里注入一份零依据诊断直接验证
    守卫逻辑本身（has_grounding_evidence 与 on_alarm_created 的拦截）。
    """
    from app.models.ai import AIDiagnosis
    from app.models.alarm import Alarm
    from app.models.device import Device
    from app.models.maintenance import WorkOrder
    from app.services import data_chain, diagnosis_flow
    from sqlalchemy import select

    device = client.post(f"{API}/devices", json={"device_code": "C-GUARD-1", "name": "C-GUARD-1"}).json()
    dev = db_session.get(Device, device["id"])
    alarm = Alarm(
        device_id=dev.id,
        component_name="Methane",
        alarm_type="process",
        severity="warning",
        message="manual alarm without any data",
        status="active",
    )
    db_session.add(alarm)
    db_session.flush()

    ungrounded = AIDiagnosis(
        device_id=dev.id,
        component_name="Methane",
        symptom="unknown",
        diagnosis="无依据的推测",
        confidence=0.4,
        recommendation="人工核实",
        alarm_id=alarm.id,
        source="alarm_auto",
        evidence={"points": 0, "rule_id": None, "knowledge": [], "anomaly": None},
    )
    db_session.add(ungrounded)
    db_session.flush()
    assert diagnosis_flow.has_grounding_evidence(ungrounded) is False
    items = diagnosis_flow.evidence_items_from_snapshot(ungrounded.evidence, component_name="Methane")
    assert [i["source_type"] for i in items] == ["AI_INFERENCE"]

    monkeypatch.setattr(
        diagnosis_flow, "diagnose_alarm", lambda db, alarm, source="alarm_auto", **kw: ungrounded
    )
    diagnosis, wo = data_chain.on_alarm_created(db_session, alarm)
    assert diagnosis is not None  # 诊断照常落库
    assert wo is None  # 无依据 -> 不建工单
    assert "work_order_skipped_reason" in (diagnosis.evidence or {})
    assert db_session.scalar(select(WorkOrder).where(WorkOrder.alarm_id == alarm.id)) is None


# ---------------------------------------------------------------- eval tools
def _load_eval_module():
    path = Path(__file__).resolve().parent.parent / "tools" / "eval_ai_models.py"
    spec = importlib.util.spec_from_file_location("eval_ai_models", path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def test_eval_ai_models_metrics():
    mod = _load_eval_module()
    m = mod.compute_anomaly_metrics([0, 0, 1, 1, 0, 1, 0, 0, 1, 0], [0, 1, 1, 1, 0, 0, 0, 0, 1, 0])
    assert m["Precision"] == 0.75 and m["Recall"] == 0.75 and m["F1"] == 0.75
    assert m["False_Positive_Rate"] == round(1 / 6, 4)
    d = mod.compute_diagnosis_metrics(
        [
            {"actual_cause": "A", "predicted_causes": ["A", "B"]},
            {"actual_cause": "B", "predicted_causes": ["A", "B"]},
            {"actual_cause": "C", "predicted_causes": ["A"]},
            {"actual_cause": "?", "predicted_causes": ["UNKNOWN_FAULT"], "is_unknown_fault": True},
        ]
    )
    assert d["Top1_Accuracy"] == round(1 / 3, 4)
    assert d["Top3_Accuracy"] == round(2 / 3, 4)
    assert d["Misdiagnosis_Rate"] == round(1 / 3, 4)
    assert d["Unknown_Fault_Recognition_Rate"] == 1.0
