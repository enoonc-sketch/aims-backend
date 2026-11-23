# -*- coding: utf-8 -*-
"""RAG 混合检索延迟冒烟（SQLite 路径）：合成 N 条 chunk 后跑若干查询，
报告平均 / P95 / 最大延迟。注意：这是万级冒烟，不是百万级验证；
PostgreSQL 路径的规模验证需在真实 PG + pgvector 环境另行进行。

用法：python tools/rag_latency_smoke.py [--chunks 10000] [--queries 50]
"""
from __future__ import annotations

import argparse
import os
import random
import statistics
import sys
import tempfile
import time
from pathlib import Path

ROOT_DIR = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT_DIR))
os.chdir(ROOT_DIR)

TOPICS = [
    ("sample pump flow low", "sample pump", "FLOW_LOW"),
    ("FID flame out detector", "FID", "FID_FLAME_OUT"),
    ("carrier gas pressure drop", "carrier gas", "CARRIER_LOW"),
    ("column replacement procedure", "column", None),
    ("calibration gas purity check", "calibration", None),
    ("oven temperature unstable", "oven", "TEMP_UNSTABLE"),
    ("detector baseline drift", "detector", None),
    ("sample line leak test", "sample line", None),
]
MODELS = ["GC-2000", "FTIR-500", "CEMS-2000", "GC-7890B"]
EMB_DIM = 32


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--chunks", type=int, default=10000)
    ap.add_argument("--queries", type=int, default=50)
    args = ap.parse_args()

    tmp = tempfile.mkdtemp(prefix="aims_rag_smoke_")
    os.environ["DATABASE_URL"] = f"sqlite:///{tmp}/smoke.db"
    os.environ.setdefault("SECRET_KEY", "rag-smoke-secret-key-0123456789")
    os.environ["AUTO_INIT_DB"] = "false"

    from app.core import config as config_mod

    config_mod.get_settings.cache_clear()
    from app.db.base import Base
    from app.db.session import get_engine, get_session_factory
    import app.models  # noqa: F401
    from app.db.init_db import _ensure_sqlite_knowledge_fts
    from app.models.knowledge import KnowledgeChunk, KnowledgeDocument
    from app.services.rag import search_hybrid

    engine = get_engine()
    Base.metadata.create_all(bind=engine)
    _ensure_sqlite_knowledge_fts(engine)

    rng = random.Random(42)
    db = get_session_factory()()
    t0 = time.perf_counter()
    try:
        docs = []
        for i, model in enumerate(MODELS):
            doc = KnowledgeDocument(title=f"Manual {model}", doc_type="manual", status="ready")
            db.add(doc)
            db.flush()
            docs.append(doc)
        batch = []
        for i in range(args.chunks):
            topic, comp, code = TOPICS[i % len(TOPICS)]
            model = MODELS[i % len(MODELS)]
            emb = [rng.random() for _ in range(EMB_DIM)]
            batch.append(KnowledgeChunk(
                document_id=docs[i % len(docs)].id,
                chunk_index=i,
                content=(f"{topic}: troubleshooting step {i} for {model}. "
                         f"Check the {comp}, verify pressures and seals, "
                         f"record readings and compare with baseline values."),
                embedding=emb,
                device_model=model,
                component=comp,
                alarm_code=code,
                solution=f"Inspect {comp} and follow the standard procedure.",
                document_source=f"Manual {model}",
                document_version="1.0",
            ))
            if len(batch) >= 1000:
                db.add_all(batch)
                db.commit()
                batch = []
        if batch:
            db.add_all(batch)
            db.commit()
        insert_s = time.perf_counter() - t0

        q_emb = [rng.random() for _ in range(EMB_DIM)]
        latencies = []
        for qi in range(args.queries):
            topic, comp, code = TOPICS[qi % len(TOPICS)]
            model = MODELS[qi % len(MODELS)]
            t1 = time.perf_counter()
            hits, _ = search_hybrid(
                db, topic, limit=5, query_embedding=q_emb,
                device_model=model, component=comp, alarm_code=code,
                persist_trace=False,
            )
            latencies.append((time.perf_counter() - t1) * 1000)
            assert hits, f"query {qi} returned no hits"
    finally:
        db.close()

    latencies.sort()
    p95 = latencies[max(0, int(len(latencies) * 0.95) - 1)]
    print(f"chunks={args.chunks} insert={insert_s:.1f}s queries={args.queries}")
    print(f"latency ms: mean={statistics.mean(latencies):.1f} "
          f"p50={statistics.median(latencies):.1f} p95={p95:.1f} max={latencies[-1]:.1f}")
    print(f"(smoke DB: {tmp}/smoke.db)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
