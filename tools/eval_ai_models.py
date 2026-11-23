# -*- coding: utf-8 -*-
"""AI 模型离线评测指标计算器（阶段 C，任务书 7.5 节）。

异常检测指标：Precision / Recall / F1 / False Positive Rate。
诊断指标：Top-1 / Top-3 Accuracy、误诊率、未知故障识别率。
预测指标（MAE/RMSE/MAPE/Bias/Coverage）由 VerifiedForecastingEngine 的
回测直接产出，不在此重复。

用法：
  # 对 JSON 数据集算指标（格式见下方 --demo 输出）
  python tools/eval_ai_models.py --anomaly cases.json
  python tools/eval_ai_models.py --diagnosis cases.json
  # 无数据集时跑内置小样本自检，确认公式无误
  python tools/eval_ai_models.py --demo

异常数据集格式：[{"y_true": 0/1, "y_pred": 0/1}, ...] 或 {"y_true": [...], "y_pred": [...]}
诊断数据集格式：[{"actual_cause": "...", "predicted_causes": ["...", ...],
                  "is_unknown_fault": false}, ...]（未知故障的正确输出为 "UNKNOWN_FAULT"）
"""
from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

import numpy as np


def compute_anomaly_metrics(y_true: list[int], y_pred: list[int]) -> dict[str, float]:
    """异常检测四项核心指标：Precision, Recall, F1, False Positive Rate。"""
    yt = np.array(y_true, dtype=int)
    yp = np.array(y_pred, dtype=int)
    if yt.shape != yp.shape:
        raise ValueError(f"y_true / y_pred 长度不一致: {yt.shape} vs {yp.shape}")

    tp = int(np.sum((yt == 1) & (yp == 1)))
    fp = int(np.sum((yt == 0) & (yp == 1)))
    tn = int(np.sum((yt == 0) & (yp == 0)))
    fn = int(np.sum((yt == 1) & (yp == 0)))

    precision = tp / (tp + fp) if (tp + fp) > 0 else 0.0
    recall = tp / (tp + fn) if (tp + fn) > 0 else 0.0
    f1 = (2 * precision * recall / (precision + recall)) if (precision + recall) > 0 else 0.0
    fpr = fp / (fp + tn) if (fp + tn) > 0 else 0.0

    return {
        "Precision": round(precision, 4),
        "Recall": round(recall, 4),
        "F1": round(f1, 4),
        "False_Positive_Rate": round(fpr, 4),
        "TP": tp,
        "FP": fp,
        "TN": tn,
        "FN": fn,
    }


def compute_diagnosis_metrics(eval_cases: list[dict]) -> dict[str, float]:
    """诊断四项指标：Top-1 / Top-3 Accuracy、误诊率、未知故障识别率。

    误诊率口径：已知故障用例中，真实根因不在 Top-3 且首选不是
    UNKNOWN_FAULT（即系统自信地给出了错误结论）的占比。
    """
    known_cases = [c for c in eval_cases if not c.get("is_unknown_fault", False)]
    unknown_cases = [c for c in eval_cases if c.get("is_unknown_fault", False)]

    top1_hits = 0
    top3_hits = 0
    misdiagnosed = 0
    for c in known_cases:
        actual = c["actual_cause"]
        preds = c.get("predicted_causes", [])
        if preds and preds[0] == actual:
            top1_hits += 1
        if actual in preds[:3]:
            top3_hits += 1
        elif preds and preds[0] != "UNKNOWN_FAULT":
            misdiagnosed += 1

    unknown_correct = sum(
        1 for c in unknown_cases if (c.get("predicted_causes") and c["predicted_causes"][0] == "UNKNOWN_FAULT")
    )

    n_known = len(known_cases)
    n_unknown = len(unknown_cases)
    return {
        "Top1_Accuracy": round(top1_hits / n_known, 4) if n_known else 0.0,
        "Top3_Accuracy": round(top3_hits / n_known, 4) if n_known else 0.0,
        "Misdiagnosis_Rate": round(misdiagnosed / n_known, 4) if n_known else 0.0,
        "Unknown_Fault_Recognition_Rate": round(unknown_correct / n_unknown, 4) if n_unknown else 0.0,
        "known_cases": n_known,
        "unknown_cases": n_unknown,
    }


def _load_anomaly(path: Path) -> tuple[list[int], list[int]]:
    data = json.loads(path.read_text(encoding="utf-8"))
    if isinstance(data, dict):
        return list(data["y_true"]), list(data["y_pred"])
    return [int(r["y_true"]) for r in data], [int(r["y_pred"]) for r in data]


def _demo() -> int:
    anomaly = compute_anomaly_metrics(
        y_true=[0, 0, 1, 1, 0, 1, 0, 0, 1, 0],
        y_pred=[0, 1, 1, 1, 0, 0, 0, 0, 1, 0],
    )
    diagnosis = compute_diagnosis_metrics(
        [
            {"actual_cause": "气路堵塞", "predicted_causes": ["气路堵塞", "检测器漂移"]},
            {"actual_cause": "检测器漂移", "predicted_causes": ["气路堵塞", "检测器漂移"]},
            {"actual_cause": "传感器冻结", "predicted_causes": ["检测器漂移"]},
            {"actual_cause": "?", "predicted_causes": ["UNKNOWN_FAULT"], "is_unknown_fault": True},
        ]
    )
    print(json.dumps({"anomaly_demo": anomaly, "diagnosis_demo": diagnosis}, ensure_ascii=False, indent=2))
    # 自检：公式手算核对（TP=3, FP=1, TN=5, FN=1 → P=0.75, R=0.75, FPR=1/6）
    assert anomaly["Precision"] == 0.75 and anomaly["Recall"] == 0.75
    assert diagnosis["Top1_Accuracy"] == round(1 / 3, 4)
    assert diagnosis["Unknown_Fault_Recognition_Rate"] == 1.0
    print("demo self-check OK")
    return 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="AI 模型离线评测指标计算器（阶段 C）")
    ap.add_argument("--anomaly", type=Path, help="异常检测评测集 JSON")
    ap.add_argument("--diagnosis", type=Path, help="诊断评测集 JSON")
    ap.add_argument("--demo", action="store_true", help="跑内置小样本自检")
    args = ap.parse_args(argv)

    if args.demo or (not args.anomaly and not args.diagnosis):
        return _demo()
    out: dict = {}
    if args.anomaly:
        y_true, y_pred = _load_anomaly(args.anomaly)
        out["anomaly"] = compute_anomaly_metrics(y_true, y_pred)
    if args.diagnosis:
        cases = json.loads(args.diagnosis.read_text(encoding="utf-8"))
        out["diagnosis"] = compute_diagnosis_metrics(cases)
    print(json.dumps(out, ensure_ascii=False, indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main())
