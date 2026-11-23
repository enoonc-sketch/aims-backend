"""Lightweight RAG helpers + Stage B hybrid retrieval.

- Offline: keyword + simple bag-of-words cosine similarity over knowledge_chunks
- Optional: call OpenAI-compatible embeddings when AI_API_KEY is set, store vectors
- Hybrid (search_hybrid): multi-channel recall (vector / lexical / metadata
  exact-match) fused with Reciprocal Rank Fusion, then a domain reranker
  (model/component/alarm-code consistency, solution presence, authority
  weight). Every search persists a RagRetrievalTrace row.
  - PostgreSQL with a real pgvector column: three-channel recall + RRF in SQL.
  - SQLite / JSON-embedding PostgreSQL: FTS5 (SQLite) + bag-of-words + vector
    cosine + metadata channels fused by rank in the application layer.
`search_chunks` keeps its original signature/return shape and delegates to
`search_hybrid`, so existing callers (diagnosis_flow, studio_data, API) are
unaffected.
"""
from __future__ import annotations

import logging
import math
import re
import time
import uuid
from dataclasses import dataclass, field
from typing import Optional

import httpx
from sqlalchemy import select, text
from sqlalchemy.orm import Session, sessionmaker

from app.core.config import settings
from app.models.knowledge import KnowledgeChunk, KnowledgeDocument, RagRetrievalTrace

logger = logging.getLogger("aims.rag")


_TOKEN = re.compile(r"[a-zA-Z0-9\u4e00-\u9fff]+")


def _tokenize(text: str) -> list[str]:
    return [t.lower() for t in _TOKEN.findall(text or "") if len(t) > 1]


def _bow(text: str) -> dict[str, float]:
    tokens = _tokenize(text)
    if not tokens:
        return {}
    freq: dict[str, float] = {}
    for t in tokens:
        freq[t] = freq.get(t, 0.0) + 1.0
    # l2 normalize
    norm = math.sqrt(sum(v * v for v in freq.values())) or 1.0
    return {k: v / norm for k, v in freq.items()}


def _cosine(a: dict[str, float], b: dict[str, float]) -> float:
    if not a or not b:
        return 0.0
    # iterate smaller
    if len(a) > len(b):
        a, b = b, a
    return sum(v * b.get(k, 0.0) for k, v in a.items())


async def embed_texts(texts: list[str], db: Optional[Session] = None) -> Optional[list[list[float]]]:
    """Real embedding vectors: local GGUF embedding model first (if downloaded),
    then OpenAI-compatible API, else None (caller falls back to bag-of-words)."""
    if not texts:
        return None

    if db is not None:
        from starlette.concurrency import run_in_threadpool
        from app.services import llm_local

        local_vecs = await run_in_threadpool(llm_local.embed_local, db, texts)
        if local_vecs:
            return local_vecs

    if not settings.AI_API_KEY:
        return None
    try:
        async with httpx.AsyncClient(timeout=60) as client:
            resp = await client.post(
                f"{settings.AI_API_BASE}/embeddings",
                headers={"Authorization": f"Bearer {settings.AI_API_KEY}"},
                json={"model": settings.AI_EMBEDDING_MODEL, "input": texts},
            )
            resp.raise_for_status()
            data = resp.json()
            # ensure sorted by index
            items = sorted(data["data"], key=lambda x: x["index"])
            return [it["embedding"] for it in items]
    except Exception:
        return None


def _vec_cosine(a: list[float], b: list[float]) -> float:
    if not a or not b or len(a) != len(b):
        return 0.0
    dot = sum(x * y for x, y in zip(a, b))
    na = math.sqrt(sum(x * x for x in a)) or 1.0
    nb = math.sqrt(sum(y * y for y in b)) or 1.0
    return dot / (na * nb)


def _fts_match_expr(query: str, max_terms: int = 24) -> Optional[str]:
    """Build an FTS5 MATCH expression for the knowledge_chunks_fts table.

    The table uses the `trigram` tokenizer (not the default unicode61),
    because unicode61 never splits CJK text into words — a whole run of
    Chinese characters becomes a single token, so word-level OR queries
    never match. Trigram indexes every overlapping 3-character window
    instead, which supports substring search for Chinese (and still works
    for English). Its one limitation: a MATCH term must be >= 3 characters,
    so we slide a 3-char window over the (whitespace-stripped) query rather
    than OR-ing individual words/characters.
    """
    raw = re.sub(r"\s+", "", query)
    terms: set[str] = set()
    for i in range(len(raw) - 2):
        terms.add(raw[i:i + 3])
        if len(terms) >= max_terms:
            break
    # also keep whole latin/number tokens (>=3 chars) verbatim for exact hits
    terms.update(t for t in re.findall(r"[a-zA-Z0-9]{3,}", query.lower()))
    if not terms:
        return None
    return " OR ".join(f'"{t}"' for t in terms)


def _sqlite_fts_candidates(db: Session, query: str, limit: int) -> Optional[dict[int, float]]:
    """Narrow the candidate set via the knowledge_chunks_fts virtual table
    (SQLite only), returning {chunk_id: relevance_score} ordered by bm25.

    This also stands in for the bag-of-words score on Chinese content: since
    _tokenize/_bow treat a whole run of CJK characters as a single token
    (no word segmentation), the cosine-similarity path below often scores
    genuine Chinese matches as 0. FTS's trigram-based rank doesn't have that
    problem, so callers should blend it in rather than only using it to
    pre-filter rows.

    Returns None (caller falls back to a full scan / pure bow scoring) when
    SQLite's FTS5 module or the fts table isn't available — e.g. a DB
    created before this feature, or a Python sqlite3 build without FTS5.
    """
    if not settings.is_sqlite:
        return None
    match_expr = _fts_match_expr(query)
    if not match_expr:
        return None
    try:
        rows = db.execute(
            text(
                "SELECT rowid FROM knowledge_chunks_fts "
                "WHERE knowledge_chunks_fts MATCH :expr "
                "ORDER BY bm25(knowledge_chunks_fts) LIMIT :limit"
            ),
            {"expr": match_expr, "limit": limit},
        ).all()
        ids = [r[0] for r in rows]
        # Turn bm25 rank order into a descending pseudo-score in (0, 1] so it
        # can be compared/blended with cosine similarity scores below.
        n = len(ids)
        return {cid: 1.0 - 0.5 * (i / n) for i, cid in enumerate(ids)} if n else {}
    except Exception:
        return None


# ---------------------------------------------------------------------------
# Stage B hybrid retrieval: multi-channel recall + RRF fusion + rerank
# ---------------------------------------------------------------------------

_RRF_K = 60.0
_W_VECTOR = 1.2
_W_LEXICAL = 1.0
_W_BOW = 0.8
_W_META = 1.5


@dataclass
class _Hit:
    chunk: KnowledgeChunk
    title: str
    rrf_score: float = 0.0
    rerank_score: float = 0.0
    rerank_reasons: list[str] = field(default_factory=list)
    vector_rank: Optional[int] = None
    lexical_rank: Optional[int] = None
    bow_rank: Optional[int] = None
    meta_rank: Optional[int] = None


def _rrf(rank: Optional[int], weight: float) -> float:
    return weight / (_RRF_K + rank) if rank else 0.0


def _domain_rerank(
    hits: list[_Hit],
    *,
    device_model: Optional[str] = None,
    component: Optional[str] = None,
    alarm_code: Optional[str] = None,
) -> list[_Hit]:
    """Industrial domain reranker: model consistency, alarm-code hit,
    component consistency, structured-solution presence, authority weight."""
    for h in hits:
        c = h.chunk
        score = h.rrf_score * 100.0
        reasons = [f"RRF融合基分:{h.rrf_score:.4f}"]
        if device_model and c.device_model:
            if c.device_model.strip().lower() == device_model.strip().lower():
                score *= 1.35
                reasons.append("设备型号完全一致(+35%)")
            else:
                score *= 0.65
                reasons.append("设备型号不一致降权(-35%)")
        if alarm_code and c.alarm_code:
            if c.alarm_code.strip().lower() == alarm_code.strip().lower():
                score *= 1.40
                reasons.append("故障/报警代码精确匹配(+40%)")
        if component and c.component:
            if c.component.strip().lower() == component.strip().lower():
                score *= 1.20
                reasons.append("关键部件一致(+20%)")
        if c.solution and c.solution.strip():
            score *= 1.15
            reasons.append("包含结构化维修步骤(+15%)")
        auth_w = float(c.authority_weight or 1.0)
        if abs(auth_w - 1.0) > 1e-4:
            score *= auth_w
            reasons.append(f"文档权威权重(x{auth_w:.2f})")
        h.rerank_score = round(score, 4)
        h.rerank_reasons = reasons
    hits.sort(key=lambda x: x.rerank_score, reverse=True)
    return hits


def _active_stmt():
    return select(KnowledgeChunk, KnowledgeDocument.title).join(
        KnowledgeDocument, KnowledgeDocument.id == KnowledgeChunk.document_id
    ).where(KnowledgeChunk.is_active == 1)


def _meta_channel_ids(
    db: Session,
    *,
    device_model: Optional[str],
    component: Optional[str],
    alarm_code: Optional[str],
    recall: int,
) -> dict[int, int]:
    """Metadata exact-match channel: {chunk_id: rank} (alarm 10 / model 5 /
    component 3, same weighting as the PG SQL channel)."""
    if not (device_model or component or alarm_code):
        return {}
    from sqlalchemy import case, or_

    # Score and rank in SQL — loading every matching row into Python just
    # to score it was a measurable cost at 10k chunks (a common device_model
    # matches thousands of rows).
    score_expr = (
        case((KnowledgeChunk.alarm_code == alarm_code, 10), else_=0)
        if alarm_code else 0
    ) + (
        case((KnowledgeChunk.device_model == device_model, 5), else_=0)
        if device_model else 0
    ) + (
        case((KnowledgeChunk.component == component, 3), else_=0)
        if component else 0
    )
    conds = []
    if alarm_code:
        conds.append(KnowledgeChunk.alarm_code == alarm_code)
    if device_model:
        conds.append(KnowledgeChunk.device_model == device_model)
    if component:
        conds.append(KnowledgeChunk.component == component)
    stmt = (
        select(KnowledgeChunk.id, score_expr.label("ms"))
        .where(KnowledgeChunk.is_active == 1, or_(*conds))
        .order_by(score_expr.desc(), KnowledgeChunk.id)
        .limit(recall)
    )
    return {cid: i + 1 for i, (cid, _ms) in enumerate(db.execute(stmt).all())}


def _app_layer_hybrid(
    db: Session,
    query: str,
    *,
    limit: int,
    query_embedding: Optional[list[float]],
    device_family: Optional[str],
    device_model: Optional[str],
    component: Optional[str],
    alarm_code: Optional[str],
) -> tuple[list[_Hit], dict]:
    """Application-layer hybrid search (SQLite, and PostgreSQL in
    JSON-embedding mode). Channels: FTS5 (SQLite only), bag-of-words,
    vector cosine (kept — never dropped), metadata exact match; fused by
    rank with RRF. Only is_active=1 chunks participate."""
    recall = max(limit * 6, 30)

    # --- FTS5 channel (SQLite; None when unavailable) ---
    fts_scores = _sqlite_fts_candidates(db, query, recall)
    fts_ranks: dict[int, int] = {}
    if fts_scores:
        ordered = sorted(fts_scores.items(), key=lambda kv: -kv[1])
        fts_ranks = {cid: i + 1 for i, (cid, _) in enumerate(ordered)}

    # --- metadata channel ---
    meta_ranks = _meta_channel_ids(
        db, device_model=device_model, component=component,
        alarm_code=alarm_code, recall=recall,
    )

    pool_ids = set(fts_ranks) | set(meta_ranks)

    stmt = _active_stmt()
    if device_family:
        stmt = stmt.where(
            (KnowledgeChunk.device_family == device_family)
            | (KnowledgeChunk.device_family.is_(None))
        )
    if pool_ids:
        stmt = stmt.where(KnowledgeChunk.id.in_(pool_ids))
    rows = db.execute(stmt).all()
    # Nothing from FTS/metadata — fall back to a full scan scored by
    # bag-of-words/vector (the pre-Stage-B behaviour), so a chunk FTS
    # missed can still surface.
    if not rows:
        rows = db.execute(_active_stmt()).all()
        if device_family:
            rows = [
                (c, t) for c, t in rows
                if c.device_family is None or c.device_family == device_family
            ]
    if not rows:
        return [], {"vector_hits": [], "lexical_hits": [], "meta_hits": []}

    # --- vector channel, ranked over the loaded pool ---
    # Ranking vectors only inside the FTS/metadata pool (or the full-scan
    # fallback pool) matches the pre-Stage-B cost profile: loading every
    # embedding in the KB per query dominated latency at 10k chunks
    # (~340 ms of ~500 ms in the latency smoke), while the cosine math
    # itself was ~70 ms. The channel is kept in both tiers.
    vector_ranks: dict[int, int] = {}
    if query_embedding:
        scored_v: list[tuple[int, float]] = []
        for chunk, _title in rows:
            emb = chunk.embedding
            if emb is None:
                continue
            emb_list = list(emb) if not isinstance(emb, list) else emb
            if len(emb_list) != len(query_embedding):
                continue
            sim = _vec_cosine(query_embedding, emb_list)
            if sim > 0:
                scored_v.append((chunk.id, sim))
        scored_v.sort(key=lambda x: (-x[1], x[0]))
        vector_ranks = {cid: i + 1 for i, (cid, _) in enumerate(scored_v[:recall])}

    # --- bag-of-words channel over the pool ---
    q_bow = _bow(query)
    q_lower = query.lower()
    bow_scored: list[tuple[int, float]] = []
    for chunk, _title in rows:
        s = _cosine(q_bow, _bow(chunk.content))
        if q_lower and q_lower in (chunk.content or "").lower():
            s += 0.25
        if s > 0:
            bow_scored.append((chunk.id, s))
    bow_scored.sort(key=lambda x: (-x[1], x[0]))
    bow_ranks = {cid: i + 1 for i, (cid, _) in enumerate(bow_scored[:recall])}

    hits: list[_Hit] = []
    for chunk, title in rows:
        v_r, f_r, b_r, m_r = (
            vector_ranks.get(chunk.id),
            fts_ranks.get(chunk.id),
            bow_ranks.get(chunk.id),
            meta_ranks.get(chunk.id),
        )
        rrf = (
            _rrf(v_r, _W_VECTOR)
            + _rrf(f_r, _W_LEXICAL)
            + _rrf(b_r, _W_BOW)
            + _rrf(m_r, _W_META)
        )
        if rrf <= 0:
            continue
        hits.append(_Hit(
            chunk=chunk, title=title or "", rrf_score=round(rrf, 6),
            vector_rank=v_r, lexical_rank=f_r, bow_rank=b_r, meta_rank=m_r,
        ))
    hits.sort(key=lambda h: (-h.rrf_score, h.chunk.id))

    debug = {
        "vector_hits": [{"id": k, "rank": v} for k, v in vector_ranks.items()],
        "lexical_hits": (
            [{"id": k, "rank": v, "channel": "fts"} for k, v in fts_ranks.items()]
            + [{"id": k, "rank": v, "channel": "bow"} for k, v in bow_ranks.items()]
        ),
        "meta_hits": [{"id": k, "rank": v} for k, v in meta_ranks.items()],
    }
    return hits, debug


_PG_VECTOR_CACHE: dict[int, bool] = {}


def _pg_embedding_is_vector(db: Session) -> bool:
    """True when running on PostgreSQL AND knowledge_chunks.embedding is a
    real pgvector `vector` column (not JSON storage). Cached per engine."""
    bind = db.get_bind()
    if bind is None or bind.dialect.name != "postgresql":
        return False
    key = id(bind.engine if hasattr(bind, "engine") else bind)
    if key in _PG_VECTOR_CACHE:
        return _PG_VECTOR_CACHE[key]
    try:
        row = db.execute(text(
            "SELECT udt_name FROM information_schema.columns "
            "WHERE table_name = 'knowledge_chunks' AND column_name = 'embedding'"
        )).first()
        result = bool(row and row[0] == "vector")
    except Exception:
        result = False
    _PG_VECTOR_CACHE[key] = result
    return result


def _build_pg_rrf_sql() -> str:
    """Three-channel recall + RRF fusion in SQL (PostgreSQL + pgvector +
    pg_trgm). Channels query the table directly so the ivfflat/HNSW and
    GIN indexes stay usable; returns ids + per-channel ranks + RRF score."""
    return """
        WITH vector_search AS (
            SELECT id,
                   ROW_NUMBER() OVER (ORDER BY embedding <=> CAST(:vec AS vector)) AS v_rank
            FROM knowledge_chunks
            WHERE is_active = 1
              AND (:device_family IS NULL OR device_family IS NULL OR device_family = :device_family)
              AND :vec IS NOT NULL AND embedding IS NOT NULL
            ORDER BY embedding <=> CAST(:vec AS vector)
            LIMIT :recall_limit
        ),
        lexical_search AS (
            SELECT id,
                   ROW_NUMBER() OVER (ORDER BY similarity(content, :query_text) DESC) AS l_rank
            FROM knowledge_chunks
            WHERE is_active = 1
              AND (:device_family IS NULL OR device_family IS NULL OR device_family = :device_family)
              AND :query_text <> ''
              AND (similarity(content, :query_text) > 0.05 OR content ILIKE :like_pat)
            ORDER BY similarity(content, :query_text) DESC
            LIMIT :recall_limit
        ),
        meta_search AS (
            SELECT id,
                   ROW_NUMBER() OVER (
                       ORDER BY
                           (CASE WHEN :alarm_code IS NOT NULL AND alarm_code = :alarm_code THEN 10 ELSE 0 END) +
                           (CASE WHEN :device_model IS NOT NULL AND device_model = :device_model THEN 5 ELSE 0 END) +
                           (CASE WHEN :component IS NOT NULL AND component = :component THEN 3 ELSE 0 END) DESC
                   ) AS m_rank
            FROM knowledge_chunks
            WHERE is_active = 1
              AND (:device_family IS NULL OR device_family IS NULL OR device_family = :device_family)
              AND ((:alarm_code IS NOT NULL AND alarm_code = :alarm_code)
                   OR (:device_model IS NOT NULL AND device_model = :device_model)
                   OR (:component IS NOT NULL AND component = :component))
            LIMIT :recall_limit
        ),
        rrf_union AS (
            SELECT
                COALESCE(v.id, l.id, m.id) AS chunk_id,
                v.v_rank, l.l_rank, m.m_rank,
                (
                    COALESCE(1.0 / (60.0 + v.v_rank), 0.0) * 1.2 +
                    COALESCE(1.0 / (60.0 + l.l_rank), 0.0) * 1.0 +
                    COALESCE(1.0 / (60.0 + m.m_rank), 0.0) * 1.5
                ) AS rrf_score
            FROM vector_search v
            FULL OUTER JOIN lexical_search l ON v.id = l.id
            FULL OUTER JOIN meta_search m ON COALESCE(v.id, l.id) = m.id
        )
        SELECT chunk_id, v_rank, l_rank, m_rank, rrf_score
        FROM rrf_union
        ORDER BY rrf_score DESC
        LIMIT :recall_limit
    """


def _pg_hybrid(
    db: Session,
    query: str,
    *,
    limit: int,
    query_embedding: Optional[list[float]],
    device_family: Optional[str],
    device_model: Optional[str],
    component: Optional[str],
    alarm_code: Optional[str],
) -> tuple[list[_Hit], dict]:
    """PostgreSQL SQL-side hybrid search. Raises on any SQL problem (missing
    pg_trgm, dimension mismatch, ...) — the caller falls back to the
    application-layer path."""
    recall = max(limit * 6, 30)
    vec_str = None
    if query_embedding and len(query_embedding) == settings.AI_EMBEDDING_DIM:
        vec_str = "[" + ",".join(f"{float(x):.6f}" for x in query_embedding) + "]"
    rows = db.execute(
        text(_build_pg_rrf_sql()),
        {
            "vec": vec_str,
            "query_text": query or "",
            "like_pat": f"%{query}%" if query else "%",
            "device_family": device_family,
            "device_model": device_model,
            "component": component,
            "alarm_code": alarm_code,
            "recall_limit": recall,
        },
    ).fetchall()
    if not rows:
        return [], {"vector_hits": [], "lexical_hits": [], "meta_hits": []}

    ids = [r.chunk_id for r in rows]
    chunk_rows = db.execute(
        _active_stmt().where(KnowledgeChunk.id.in_(ids))
    ).all()
    by_id = {c.id: (c, t) for c, t in chunk_rows}
    hits: list[_Hit] = []
    for r in rows:
        got = by_id.get(r.chunk_id)
        if got is None:
            continue
        chunk, title = got
        hits.append(_Hit(
            chunk=chunk, title=title or "",
            rrf_score=round(float(r.rrf_score), 6),
            vector_rank=r.v_rank, lexical_rank=r.l_rank, meta_rank=r.m_rank,
        ))
    debug = {
        "vector_hits": [{"id": h.chunk.id, "rank": h.vector_rank} for h in hits if h.vector_rank],
        "lexical_hits": [{"id": h.chunk.id, "rank": h.lexical_rank} for h in hits if h.lexical_rank],
        "meta_hits": [{"id": h.chunk.id, "rank": h.meta_rank} for h in hits if h.meta_rank],
    }
    return hits, debug


def _save_trace(db: Session, trace: RagRetrievalTrace) -> None:
    """Persist one retrieval trace. Written through a separate session on
    the same bind so it neither commits nor poisons the caller's
    transaction (search is called mid-flow by diagnosis code); any failure
    is logged and swallowed — a trace must never break a search."""
    try:
        bind = db.get_bind()
        kwargs = {"bind": bind, "future": True, "expire_on_commit": False}
        try:
            factory = sessionmaker(join_transaction_mode="create_savepoint", **kwargs)
        except TypeError:
            factory = sessionmaker(**kwargs)
        s = factory()
        try:
            s.add(trace)
            s.commit()
        finally:
            s.close()
    except Exception:
        logger.warning("RAG retrieval trace write failed (search unaffected)", exc_info=True)


def search_hybrid(
    db: Session,
    query: str,
    limit: int = 5,
    query_embedding: Optional[list[float]] = None,
    *,
    device_family: Optional[str] = None,
    device_model: Optional[str] = None,
    component: Optional[str] = None,
    alarm_code: Optional[str] = None,
    user_id: Optional[int] = None,
    device_id: Optional[int] = None,
    persist_trace: bool = True,
) -> tuple[list[tuple[KnowledgeChunk, str, float]], Optional[str]]:
    """Hybrid search: multi-channel recall → RRF fusion → domain rerank.

    Returns (hits, trace_id) where hits keep the legacy
    (chunk, document_title, score) shape. Score is the rerank score scaled
    back to the RRF magnitude (rerank_score / 100) so existing callers'
    `score > 0` filtering and rounding keep working.
    """
    start_ts = time.perf_counter()
    trace_id = f"rag_{uuid.uuid4().hex[:16]}"

    hits: list[_Hit] = []
    debug: dict = {"vector_hits": [], "lexical_hits": [], "meta_hits": []}
    if query or query_embedding or alarm_code or device_model or component:
        if _pg_embedding_is_vector(db):
            try:
                hits, debug = _pg_hybrid(
                    db, query, limit=limit, query_embedding=query_embedding,
                    device_family=device_family, device_model=device_model,
                    component=component, alarm_code=alarm_code,
                )
            except Exception:
                logger.exception("PG hybrid search failed; falling back to app-layer search")
                db.rollback()
                hits, debug = _app_layer_hybrid(
                    db, query, limit=limit, query_embedding=query_embedding,
                    device_family=device_family, device_model=device_model,
                    component=component, alarm_code=alarm_code,
                )
        else:
            hits, debug = _app_layer_hybrid(
                db, query, limit=limit, query_embedding=query_embedding,
                device_family=device_family, device_model=device_model,
                component=component, alarm_code=alarm_code,
            )

    rrf_snapshot = [
        {"id": h.chunk.id, "rrf": h.rrf_score,
         "vector_rank": h.vector_rank, "lexical_rank": h.lexical_rank,
         "bow_rank": h.bow_rank, "meta_rank": h.meta_rank}
        for h in hits[:15]
    ]
    reranked = _domain_rerank(
        hits, device_model=device_model, component=component, alarm_code=alarm_code,
    )[:limit]
    latency_ms = int((time.perf_counter() - start_ts) * 1000)

    if persist_trace:
        _save_trace(db, RagRetrievalTrace(
            trace_id=trace_id,
            user_id=user_id,
            device_id=device_id,
            query_text=query or "",
            filter_conditions={
                "device_family": device_family,
                "device_model": device_model,
                "component": component,
                "alarm_code": alarm_code,
            },
            vector_candidates=debug.get("vector_hits", []),
            lexical_candidates=debug.get("lexical_hits", []),
            rrf_candidates=rrf_snapshot,
            reranked_results=[
                {"chunk_id": h.chunk.id, "document_id": h.chunk.document_id,
                 "document_title": h.title, "rrf_score": h.rrf_score,
                 "rerank_score": h.rerank_score, "rerank_reasons": h.rerank_reasons,
                 "document_source": h.chunk.document_source,
                 "document_version": h.chunk.document_version}
                for h in reranked
            ],
            latency_ms=latency_ms,
        ))

    return (
        [(h.chunk, h.title, round(h.rerank_score / 100.0, 6)) for h in reranked],
        trace_id,
    )


def search_chunks(
    db: Session,
    query: str,
    limit: int = 5,
    query_embedding: Optional[list[float]] = None,
) -> list[tuple[KnowledgeChunk, str, float]]:
    """Return list of (chunk, document_title, score) sorted by relevance desc.

    Legacy entry point (diagnosis_flow / studio_data / knowledge API) —
    delegates to the Stage B hybrid engine without metadata filters.
    """
    hits, _trace_id = search_hybrid(db, query, limit=limit, query_embedding=query_embedding)
    return hits

def build_rag_context(hits: list[tuple[KnowledgeChunk, str, float]]) -> str:
    parts = []
    for i, (chunk, title, score) in enumerate(hits, 1):
        parts.append(f"[{i}] ({title}, score={score:.3f})\n{chunk.content}")
    return "\n\n".join(parts)


async def rag_answer(
    db: Session, question: str, limit: int = 5, live_context: Optional[str] = None
) -> tuple[str, list[str]]:
    """Retrieve relevant chunks (real embedding-model similarity if downloaded, else
    bag-of-words) and produce an answer (real local LLM first, then external API,
    else an offline extractive summary).

    `live_context`, when given, is a snapshot of real platform data assembled by
    app/services/ai_context.gather_live_context() — devices/gateways/measurements/
    work orders/assets/lab/alarms — and is merged in alongside the knowledge-base
    excerpts so answers can be grounded in live data even when no document chunk
    matches the question (e.g. "现在有哪些设备离线" needs no knowledge-base hit at all).
    """
    emb_list = await embed_texts([question], db=db)
    q_emb = emb_list[0] if emb_list else None
    hits = search_chunks(db, question, limit=limit, query_embedding=q_emb)
    sources = [f"{title}#chunk{chunk.id}" for chunk, title, _ in hits]

    kb_context = build_rag_context(hits) if hits else None
    if not kb_context and not live_context:
        return (
            "No relevant knowledge found in the knowledge base, and no platform data "
            "matched this question. Upload documents under Knowledge → Upload, then try again.",
            [],
        )

    context_parts = []
    if live_context:
        context_parts.append(f"平台实时数据：\n{live_context}")
    if kb_context:
        context_parts.append(f"知识库资料：\n{kb_context}")
    context = "\n\n".join(context_parts)

    prompt = (
        "You are an industrial analyzer O&M assistant. Answer the question using the "
        "following platform data and/or knowledge base excerpts. If neither is relevant "
        "to the question, say so plainly instead of guessing.\n\n"
        f"{context}\n\nQuestion: {question}\n\nAnswer:"
    )

    # try the real local model first
    from starlette.concurrency import run_in_threadpool
    from app.services import llm_local
    from app.services.ai_cores import prompts as _prompts

    system_rag = (_prompts() or {}).get("system_rag")
    local_answer = await run_in_threadpool(llm_local.chat_local, db, prompt, system_rag)
    if local_answer:
        return local_answer, sources

    # then an optional external LLM
    if settings.AI_API_KEY:
        try:
            async with httpx.AsyncClient(timeout=45) as client:
                resp = await client.post(
                    f"{settings.AI_API_BASE}/chat/completions",
                    headers={"Authorization": f"Bearer {settings.AI_API_KEY}"},
                    json={
                        "model": settings.AI_CHAT_MODEL,
                        "messages": [{"role": "user", "content": prompt}],
                    },
                )
                resp.raise_for_status()
                answer = resp.json()["choices"][0]["message"]["content"]
                return answer, sources
        except Exception:
            pass

    # offline extractive answer
    bullets = []
    if live_context:
        bullets.append(f"[平台数据]\n{live_context}")
    for i, (chunk, title, score) in enumerate(hits, 1):
        bullets.append(f"{i}. [{title}] {chunk.content}")
    answer = (
        "Based on the platform data and/or knowledge base (offline mode):\n\n"
        + "\n\n".join(bullets)
        + "\n\n(Configure AI_API_KEY, or download a local LLM in AI Center, for generative answers.)"
    )
    return answer, sources
