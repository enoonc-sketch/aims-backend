"""Stage B (RAG 2.0) hybrid retrieval tests.

Covers: structured-metadata round-trip through the API, cross-model
isolation via rerank, is_active exclusion, retrieval-trace persistence,
legacy search_chunks compatibility, PG SQL construction (no live PG —
SQLite returns False from the vector probe and the SQL is asserted as
text), and the 015 Alembic migration (upgrade/downgrade/backfill on a
temp SQLite file via subprocess).
"""
import os
import subprocess
import sys

import pytest
from sqlalchemy import select

from app.models.device import DeviceModel
from app.models.knowledge import KnowledgeChunk, KnowledgeDocument, RagRetrievalTrace
from app.services.rag import (
    _build_pg_rrf_sql,
    _pg_embedding_is_vector,
    search_chunks,
    search_hybrid,
)


def _mk_doc(db, title, model_name=None):
    model_id = None
    if model_name:
        m = DeviceModel(model_name=model_name)
        db.add(m)
        db.flush()
        model_id = m.id
    doc = KnowledgeDocument(title=title, doc_type="manual", status="ready",
                            device_model_id=model_id)
    db.add(doc)
    db.flush()
    return doc


def _mk_chunk(db, doc, content, **meta):
    chunk = KnowledgeChunk(document_id=doc.id, chunk_index=0, content=content, **meta)
    db.add(chunk)
    db.flush()
    return chunk


# ---------------------------------------------------------------- API layer

def test_chunk_metadata_roundtrip_via_api(client):
    r = client.post("/api/v1/knowledge/documents",
                    json={"title": "GC-2000 Guide", "doc_type": "manual"})
    assert r.status_code == 201, r.text
    doc_id = r.json()["id"]

    r = client.post("/api/v1/knowledge/chunks", json={
        "document_id": doc_id,
        "content": "FID flame out: verify hydrogen and air supply pressures.",
        "device_family": "GC",
        "device_model": "GC-2000",
        "component": "FID",
        "alarm_code": "FID_FLAME_OUT",
        "fault_type": "detector alarm",
        "symptom": "FID flame out",
        "solution": "Verify hydrogen and air supply pressures.",
        "document_source": "原厂维修手册",
        "document_version": "2.1",
        "authority_weight": 1.2,
    })
    assert r.status_code == 201, r.text
    body = r.json()
    assert body["device_model"] == "GC-2000"
    assert body["alarm_code"] == "FID_FLAME_OUT"
    assert body["component"] == "FID"
    assert body["document_source"] == "原厂维修手册"
    assert body["document_version"] == "2.1"
    assert body["authority_weight"] == pytest.approx(1.2)
    assert body["is_active"] == 1


def test_chunk_without_metadata_keeps_defaults(client):
    r = client.post("/api/v1/knowledge/documents", json={"title": "Plain Doc"})
    doc_id = r.json()["id"]
    r = client.post("/api/v1/knowledge/chunks",
                    json={"document_id": doc_id, "content": "plain content here"})
    assert r.status_code == 201, r.text
    body = r.json()
    assert body["device_model"] is None
    assert body["authority_weight"] == pytest.approx(1.0)
    assert body["is_active"] == 1
    assert body["document_version"] == "1.0"


def test_search_api_returns_trace_and_provenance(client, db_session):
    doc = _mk_doc(db_session, "GC-2000 Guide", "GC-2000")
    _mk_chunk(db_session, doc, "Methane reading high: check sample line leak.",
              device_model="GC-2000", component="sample line",
              document_source="GC-2000 Troubleshooting Guide", document_version="1.0")
    db_session.commit()

    r = client.get("/api/v1/knowledge/search", params={"q": "Methane reading high"})
    assert r.status_code == 200, r.text
    results = r.json()
    assert results, "expected at least one hit"
    top = results[0]
    # legacy fields preserved
    assert top["chunk_id"] and top["document_title"] == "GC-2000 Guide"
    assert top["score"] > 0
    # RAG 2.0 additions
    assert top["trace_id"] and top["trace_id"].startswith("rag_")
    assert top["document_source"] == "GC-2000 Troubleshooting Guide"
    assert top["document_version"] == "1.0"
    assert top["device_model"] == "GC-2000"


# ------------------------------------------------------------ hybrid engine

def test_cross_model_isolation(db_session):
    gc_doc = _mk_doc(db_session, "GC Guide", "GC-2000")
    ftir_doc = _mk_doc(db_session, "FTIR Guide", "FTIR-500")
    text = "Sample pump flow low: check the sample pump and filter."
    gc_chunk = _mk_chunk(db_session, gc_doc, text, device_model="GC-2000",
                         component="sample pump", solution="Replace the filter.")
    ftir_chunk = _mk_chunk(db_session, ftir_doc, text, device_model="FTIR-500",
                           component="sample pump", solution="Replace the filter.")
    db_session.commit()

    hits, _ = search_hybrid(db_session, "sample pump flow low",
                            device_model="GC-2000", limit=5)
    ids = [c.id for c, _t, _s in hits]
    assert ids, "expected hits"
    assert ids[0] == gc_chunk.id, f"GC-2000 chunk must rank first, got {ids}"
    if ftir_chunk.id in ids:
        assert ids.index(ftir_chunk.id) > ids.index(gc_chunk.id)

    # And the mirror image: querying FTIR-500 puts its chunk first.
    hits2, _ = search_hybrid(db_session, "sample pump flow low",
                             device_model="FTIR-500", limit=5)
    assert hits2 and hits2[0][0].id == ftir_chunk.id


def test_alarm_code_exact_match_wins(db_session):
    doc = _mk_doc(db_session, "Alarms", "GC-2000")
    generic = _mk_chunk(db_session, doc,
                        "Detector problem: check detector gas supplies and pressures.")
    coded = _mk_chunk(db_session, doc,
                      "Detector problem: check detector gas supplies and pressures.",
                      alarm_code="FID_FLAME_OUT", component="FID")
    db_session.commit()

    hits, _ = search_hybrid(db_session, "detector problem gas supplies",
                            alarm_code="FID_FLAME_OUT", limit=5)
    assert hits and hits[0][0].id == coded.id
    assert generic.id != hits[0][0].id


def test_inactive_chunk_excluded(db_session):
    doc = _mk_doc(db_session, "Doc", "GC-2000")
    active = _mk_chunk(db_session, doc, "Carrier gas pressure low alarm handling steps.")
    _mk_chunk(db_session, doc, "Carrier gas pressure low alarm handling steps.",
              is_active=0)
    db_session.commit()

    hits, _ = search_hybrid(db_session, "carrier gas pressure low alarm", limit=10)
    ids = [c.id for c, _t, _s in hits]
    assert active.id in ids
    assert len(ids) == 1, f"inactive chunk must not appear, got {ids}"


def test_trace_persisted(db_session):
    doc = _mk_doc(db_session, "Doc", "GC-2000")
    _mk_chunk(db_session, doc, "Column replacement procedure for the chromatograph.",
              device_model="GC-2000", component="column",
              document_source="Manual", document_version="3.0")
    db_session.commit()

    hits, trace_id = search_hybrid(db_session, "column replacement",
                                   device_model="GC-2000", limit=5)
    assert hits and trace_id
    trace = db_session.scalar(
        select(RagRetrievalTrace).where(RagRetrievalTrace.trace_id == trace_id)
    )
    assert trace is not None
    assert trace.query_text == "column replacement"
    assert trace.filter_conditions["device_model"] == "GC-2000"
    assert trace.rrf_candidates and trace.rrf_candidates[0]["rrf"] > 0
    assert trace.reranked_results and trace.reranked_results[0]["chunk_id"] == hits[0][0].id
    assert trace.reranked_results[0]["document_source"] == "Manual"
    assert trace.latency_ms >= 0


def test_search_chunks_legacy_compat(db_session):
    doc = _mk_doc(db_session, "Doc", "GC-2000")
    _mk_chunk(db_session, doc, "Calibration gas must be certified and checked for expiry.")
    db_session.commit()

    hits = search_chunks(db_session, "calibration gas expiry", limit=3)
    assert hits, "legacy search_chunks must still find the chunk"
    chunk, title, score = hits[0]
    assert title == "Doc"
    assert isinstance(score, float) and score > 0


def test_vector_channel_kept_on_sqlite(db_session):
    doc = _mk_doc(db_session, "Doc", "GC-2000")
    near = _mk_chunk(db_session, doc, "alpha beta gamma delta",
                     embedding=[1.0, 0.0, 0.0])
    _mk_chunk(db_session, doc, "alpha beta gamma delta",
              embedding=[0.0, 1.0, 0.0])
    db_session.commit()

    hits, _ = search_hybrid(db_session, "alpha beta", limit=5,
                            query_embedding=[1.0, 0.0, 0.0])
    assert hits and hits[0][0].id == near.id


# ------------------------------------------------------- PG SQL (no live PG)

def test_pg_sql_construction():
    sql = _build_pg_rrf_sql()
    assert "embedding <=> CAST(:vec AS vector)" in sql
    assert "similarity(content, :query_text)" in sql
    assert "FULL OUTER JOIN" in sql
    assert "* 1.2" in sql and "* 1.0" in sql and "* 1.5" in sql
    assert "60.0" in sql  # RRF k
    assert "is_active = 1" in sql
    for param in (":vec", ":query_text", ":like_pat", ":device_family",
                  ":device_model", ":component", ":alarm_code", ":recall_limit"):
        assert param in sql


def test_pg_vector_probe_false_on_sqlite(db_session):
    assert _pg_embedding_is_vector(db_session) is False


# ------------------------------------------------------------- migration 015

def _alembic(db_path, *args):
    env = dict(os.environ)
    env["DATABASE_URL"] = f"sqlite:///{db_path}"
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    r = subprocess.run(
        [sys.executable, "-m", "alembic", *args],
        cwd=root, env=env, capture_output=True, text=True, timeout=300,
    )
    assert r.returncode == 0, f"alembic {args} failed:\n{r.stdout}\n{r.stderr}"
    return r


def test_migration_015_upgrade_backfill(tmp_path):
    import sqlite3

    db_path = str(tmp_path / "mig.db")
    _alembic(db_path, "upgrade", "head")

    conn = sqlite3.connect(db_path)
    cols = {r[1] for r in conn.execute("PRAGMA table_info(knowledge_chunks)")}
    assert {"device_model", "alarm_code", "component", "is_active",
            "authority_weight"} <= cols
    assert conn.execute(
        "SELECT name FROM sqlite_master WHERE type='table' AND name='rag_retrieval_traces'"
    ).fetchone()

    # Roll back to 014, insert pre-015 data, upgrade again → backfill.
    _alembic(db_path, "downgrade", "014_maint_windows_ingest_log")
    conn = sqlite3.connect(db_path)
    cols = {r[1] for r in conn.execute("PRAGMA table_info(knowledge_chunks)")}
    assert "device_model" not in cols
    conn.execute("INSERT INTO device_models (model_name) VALUES ('GC-2000')")
    conn.execute("INSERT INTO knowledge_documents (title, device_model_id, status) "
                 "VALUES ('Guide', 1, 'ready')")
    conn.execute("INSERT INTO knowledge_chunks (document_id, chunk_index, content) "
                 "VALUES (1, 0, 'legacy chunk')")
    conn.execute("INSERT INTO knowledge_documents (title, status) VALUES ('NoModel', 'ready')")
    conn.execute("INSERT INTO knowledge_chunks (document_id, chunk_index, content) "
                 "VALUES (2, 0, 'orphan chunk')")
    conn.commit()
    conn.close()

    _alembic(db_path, "upgrade", "head")
    conn = sqlite3.connect(db_path)
    rows = conn.execute(
        "SELECT id, device_model, is_active, authority_weight FROM knowledge_chunks ORDER BY id"
    ).fetchall()
    assert rows[0][1] == "GC-2000", rows          # backfilled from document's model
    assert rows[1][1] is None, rows               # no model on doc → stays NULL
    assert rows[0][2] == 1 and rows[0][3] == pytest.approx(1.0)
    # 阶段 C 新增 016、阶段 F 新增 017 后 head 前移（原断言写死 015，后改为 016）；
    # 阶段 D 第四期：head 已是 017，断言随之更新（只改断言，不改迁移行为）；顺带验 016 的确认列已建
    assert conn.execute("SELECT version_num FROM alembic_version").fetchone()[0] == "017_task_executions"
    diag_cols = {r[1] for r in conn.execute("PRAGMA table_info(ai_diagnoses)")}
    assert {"confirm_status", "confirmed_by", "confirmed_cause", "repair_verification_result"} <= diag_cols
    conn.close()
