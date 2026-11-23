# -*- coding: utf-8 -*-
"""RAG 2.0 检索评测脚手架：Hit@1 / Hit@5 / MRR@5 / P95 延迟。

用法：
  # 用当前 DATABASE_URL 指向的库跑评测集
  python tools/eval_rag_benchmark.py [--dataset tests/fixtures/rag_benchmark_100.json]
                                     [--target-hit-at-5 0.85] [--persist-trace]

  # 用演示种子数据重新生成评测集（真实 chunk id，写回 fixture）
  python tools/eval_rag_benchmark.py --build-fixture

数据集格式（tests/fixtures/rag_benchmark_100.json）：
  [{"case_id": "RAG-001", "category": "...", "query_text": "...",
    "device_model": "GC-2000", "component": "FID", "alarm_code": "FID_FLAME_OUT",
    "expected_chunk_ids": [3], "expected_content_contains": "flame out"}]

expected_chunk_ids 必须指向目标库中真实存在的 chunk。评测时若 id 不存在，
回退用 expected_content_contains 按内容子串解析（并打印警告），避免换库后
整套用例静默失效。当前 fixture 由演示种子数据生成（仅 3 个 chunk、9 条用例）；
100 条目标需要真实标注的工业问答数据，缺口见阶段 B 报告。
"""
from __future__ import annotations

import argparse
import json
import os
import statistics
import sys
import time
from pathlib import Path

ROOT_DIR = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT_DIR))
os.chdir(ROOT_DIR)

DEFAULT_DATASET = ROOT_DIR / "tests" / "fixtures" / "rag_benchmark_100.json"


def _resolve_expected(db, case: dict) -> set[int]:
    from app.models.knowledge import KnowledgeChunk

    ids = set(case.get("expected_chunk_ids") or [])
    if ids:
        found = {
            cid for (cid,) in db.query(KnowledgeChunk.id)
            .filter(KnowledgeChunk.id.in_(ids)).all()
        }
        if found == ids:
            return ids
        print(f"  [warn] case {case.get('case_id')}: expected ids {sorted(ids - found)} "
              f"not in DB, falling back to content match")
    needle = (case.get("expected_content_contains") or "").lower()
    if needle:
        return {
            cid for (cid, content) in db.query(KnowledgeChunk.id, KnowledgeChunk.content).all()
            if needle in (content or "").lower()
        }
    return set()


def evaluate(dataset_path: Path, target_hit_at_5: float, persist_trace: bool) -> dict:
    from app.db.session import get_session_factory
    from app.services.rag import search_hybrid

    cases = json.loads(dataset_path.read_text(encoding="utf-8"))
    db = get_session_factory()()
    hits_at_1 = hits_at_5 = 0
    mrr_scores: list[float] = []
    latencies: list[float] = []
    unresolved = 0
    try:
        for case in cases:
            expected = _resolve_expected(db, case)
            if not expected:
                unresolved += 1
                print(f"  [skip] case {case.get('case_id')}: no expected chunk resolvable")
                continue
            t0 = time.perf_counter()
            hits, _trace = search_hybrid(
                db,
                case["query_text"],
                limit=5,
                device_model=case.get("device_model"),
                component=case.get("component"),
                alarm_code=case.get("alarm_code"),
                persist_trace=persist_trace,
            )
            latencies.append((time.perf_counter() - t0) * 1000)
            returned = [c.id for c, _t, _s in hits]
            if returned and returned[0] in expected:
                hits_at_1 += 1
            if any(cid in expected for cid in returned[:5]):
                hits_at_5 += 1
            rr = 0.0
            for rank, cid in enumerate(returned[:5], start=1):
                if cid in expected:
                    rr = 1.0 / rank
                    break
            mrr_scores.append(rr)
    finally:
        db.close()

    total = len(mrr_scores)
    report = {
        "dataset": str(dataset_path),
        "total_cases": len(cases),
        "evaluated_cases": total,
        "unresolved_cases": unresolved,
        "Hit@1": round(hits_at_1 / total, 4) if total else 0.0,
        "Hit@5": round(hits_at_5 / total, 4) if total else 0.0,
        "MRR@5": round(statistics.mean(mrr_scores), 4) if mrr_scores else 0.0,
        "P95_Latency_ms": round(sorted(latencies)[max(0, int(total * 0.95) - 1)], 1) if latencies else 0,
        "target_Hit@5": target_hit_at_5,
        "passed": bool(total) and (hits_at_5 / total) >= target_hit_at_5,
    }
    print(json.dumps(report, indent=2, ensure_ascii=False))
    return report


def build_fixture(out_path: Path) -> None:
    """Seed a throwaway demo DB and write benchmark cases whose
    expected_chunk_ids point at the real seeded chunks."""
    import tempfile

    tmp = tempfile.mkdtemp(prefix="aims_bench_seed_")
    os.environ["DATABASE_URL"] = f"sqlite:///{tmp}/bench.db"
    os.environ["SEED_DEMO_DATA"] = "true"
    os.environ.setdefault("SECRET_KEY", "bench-fixture-secret-key-0123456789")

    from app.core import config as config_mod

    config_mod.get_settings.cache_clear()
    from app.db.init_db import init_db
    from app.db.session import get_session_factory
    from app.models.knowledge import KnowledgeChunk

    init_db(seed=True)
    db = get_session_factory()()
    try:
        chunks = db.query(KnowledgeChunk).order_by(KnowledgeChunk.id).all()
        by_content = {c.content: c.id for c in chunks}
    finally:
        db.close()

    def cid(needle: str) -> int:
        for content, i in by_content.items():
            if needle.lower() in content.lower():
                return i
        raise SystemExit(f"seed chunk not found for needle: {needle!r}")

    cases = [
        {"case_id": "RAG-001", "category": "故障现象检索",
         "query_text": "Methane reading is high, what should I check?",
         "device_model": "GC-2000",
         "expected_chunk_ids": [cid("Methane reading is high")],
         "expected_content_contains": "Methane reading is high"},
        {"case_id": "RAG-002", "category": "部件检索",
         "query_text": "sample line leak check",
         "device_model": "GC-2000", "component": "sample line",
         "expected_chunk_ids": [cid("sample line leak")],
         "expected_content_contains": "sample line leak"},
        {"case_id": "RAG-003", "category": "标气检索",
         "query_text": "calibration gas purity problem",
         "expected_chunk_ids": [cid("calibration gas purity")],
         "expected_content_contains": "calibration gas purity"},
        {"case_id": "RAG-004", "category": "维修步骤检索",
         "query_text": "GC-2000 column replacement procedure",
         "device_model": "GC-2000", "component": "column",
         "expected_chunk_ids": [cid("column replacement")],
         "expected_content_contains": "column replacement"},
        {"case_id": "RAG-005", "category": "维修步骤检索",
         "query_text": "how to replace the column and leak check",
         "expected_chunk_ids": [cid("replace column")],
         "expected_content_contains": "replace column"},
        {"case_id": "RAG-006", "category": "载气检索",
         "query_text": "isolate carrier gas before maintenance",
         "expected_chunk_ids": [cid("isolate carrier gas")],
         "expected_content_contains": "isolate carrier gas"},
        {"case_id": "RAG-007", "category": "故障码精确匹配",
         "query_text": "detector flame out alarm",
         "device_model": "GC-2000", "component": "FID", "alarm_code": "FID_FLAME_OUT",
         "expected_chunk_ids": [cid("flame out")],
         "expected_content_contains": "flame out"},
        {"case_id": "RAG-008", "category": "故障现象检索",
         "query_text": "Flame Ionization Detector flame out",
         "expected_chunk_ids": [cid("Flame Ionization Detector")],
         "expected_content_contains": "Flame Ionization Detector"},
        {"case_id": "RAG-009", "category": "气源检索",
         "query_text": "hydrogen and air supply pressures for detector",
         "expected_chunk_ids": [cid("hydrogen and air supply")],
         "expected_content_contains": "hydrogen and air supply"},
    ]
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(json.dumps(cases, indent=2, ensure_ascii=False), encoding="utf-8")
    print(f"wrote {len(cases)} cases to {out_path} (seed DB: {tmp}/bench.db)")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--dataset", type=Path, default=DEFAULT_DATASET)
    ap.add_argument("--target-hit-at-5", type=float, default=0.85)
    ap.add_argument("--persist-trace", action="store_true",
                    help="also persist RagRetrievalTrace rows during evaluation")
    ap.add_argument("--build-fixture", action="store_true",
                    help="seed a demo DB and (re)write the fixture with real chunk ids")
    args = ap.parse_args()

    if args.build_fixture:
        build_fixture(args.dataset)
        return 0
    if not args.dataset.exists():
        print(f"dataset not found: {args.dataset} (run with --build-fixture first)")
        return 2
    report = evaluate(args.dataset, args.target_hit_at_5, args.persist_trace)
    return 0 if report["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
