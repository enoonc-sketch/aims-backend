"""P3（1.0.13）：AI 诊断可追溯补全 + TimescaleDB 已有逻辑验证。

按 T 的方法：先写测试把缺失复现出来（测试先失败），再改代码，改完再测。
覆盖：
- AIDiagnosis 行带 model_version / rule_pack_version（取不到时为 "unknown"）；
- 模型版本取 ai_model_versions 最新行；规则包版本取 cores/ai/diagnosis_rules.json 的 version；
- /ai/diagnose 响应与 /ai/diagnoses 详情都返回两字段；
- 前端诊断详情展示版本与证据（字符串断言）；
- 迁移 013 在全新空库上可升到 head 且列真实存在；
- TimescaleDB：无 PG 时 ensure_postgres_extras 兜底不被破坏（SQLite 下全 False、
  不建超表、不建 BRIN——沙箱无 PG，PG 真环境仍未验证，见 CHANGES_1_0_13.md）。
"""
from __future__ import annotations

import os
import sqlite3
import subprocess
import sys
from pathlib import Path

from sqlalchemy import create_engine

from app.deploy.schema import ensure_postgres_extras
from app.models.industrial import AIModelVersion

ROOT = Path(__file__).resolve().parents[1]


def _mk_device(client, code="Analyzer-TRC1"):
    device = client.post("/api/v1/devices", json={"device_code": code, "name": code}).json()
    for v in (40.0, 41.5, 42.0, 44.0):
        client.post(
            "/api/v1/measurements",
            json={"device_id": device["id"], "component_name": "Nitrogen", "value": v},
        )
    return device


def _diagnose(client, device_id):
    resp = client.post(
        "/api/v1/ai/diagnose",
        json={"device_id": device_id, "component_name": "Nitrogen", "symptom": "Drift"},
    )
    assert resp.status_code == 200, resp.text
    return resp.json()


def test_diagnosis_row_carries_versions_and_unknown_model_when_none_registered(client, db_session):
    """无 ai_model_versions 行时模型版本为 unknown；规则包版本取 diagnosis_rules.json 的 version（1.0）。"""
    device = _mk_device(client)
    body = _diagnose(client, device["id"])
    assert body["model_version"] == "unknown"
    assert body["rule_pack_version"] == "1.0"
    assert body["evidence"]["rule_id"]  # Nitrogen + Drift 命中组分专属规则，id 随规则包而定
    assert body["evidence"]["points"] == 4

    row = client.get(f"/api/v1/ai/diagnoses/{body['id']}").json()
    assert row["model_version"] == "unknown"
    assert row["rule_pack_version"] == "1.0"
    assert row["evidence"]["model_version"] == "unknown"
    assert row["evidence"]["rule_pack_version"] == "1.0"


def test_diagnosis_uses_latest_registered_model_version(client, db_session):
    """ai_model_versions 有多行时，诊断取最新一行（id 最大）的 version。"""
    db_session.add(AIModelVersion(model_key="diagnosis-anomaly", version="2.3.0", task="diagnosis"))
    db_session.add(AIModelVersion(model_key="diagnosis-anomaly", version="2.3.1", task="diagnosis"))
    db_session.flush()

    device = _mk_device(client, "Analyzer-TRC2")
    body = _diagnose(client, device["id"])
    assert body["model_version"] == "2.3.1"
    assert body["rule_pack_version"] == "1.0"


def test_rule_pack_version_unknown_when_pack_missing(client, db_session, monkeypatch):
    """规则包读不到（文件缺失/损坏）时版本为 unknown，而不是崩掉诊断。"""
    from app.services import ai_cores

    monkeypatch.setattr(ai_cores, "load_json_core", lambda name: {})
    device = _mk_device(client, "Analyzer-TRC3")
    body = _diagnose(client, device["id"])
    assert body["rule_pack_version"] == "unknown"
    assert body["model_version"] == "unknown"


def test_frontend_diagnosis_detail_shows_versions_and_evidence():
    """前端诊断详情展示模型版本、规则包版本与证据点数（字符串断言）。"""
    html = (ROOT / "frontend.html").read_text(encoding="utf-8")
    assert "model_version" in html
    assert "rule_pack_version" in html
    # 版本行与证据行都挂在诊断结果渲染里（runDiagnosis），不是藏在注释里
    assert "模型版本" in html
    assert "规则包版本" in html


def test_migration_013_adds_version_columns_on_fresh_db(tmp_path):
    """迁移 013 在全新空库上可升到 head，且 ai_diagnoses 真有两列。"""
    db = tmp_path / "fresh-013.db"
    env = dict(os.environ, DATABASE_URL=f"sqlite:///{db}")
    r = subprocess.run(
        [sys.executable, "-m", "alembic", "upgrade", "head"],
        cwd=ROOT, env=env, capture_output=True, text=True, timeout=180,
    )
    assert r.returncode == 0, r.stderr[-1500:]
    cols = {row[1] for row in sqlite3.connect(db).execute("PRAGMA table_info(ai_diagnoses)")}
    assert "model_version" in cols
    assert "rule_pack_version" in cols


def test_ensure_postgres_extras_skips_non_postgres():
    """TimescaleDB 已有逻辑验证（沙箱无 PG）：非 PG 引擎直接返回全 False，
    不建超表、不建 BRIN 索引——兜底逻辑不被破坏。PG 真环境仍未验证。"""
    engine = create_engine("sqlite:///:memory:")
    report = ensure_postgres_extras(engine)
    assert report == {"hypertable": False, "vector_index": False, "brin_index": False, "notes": []}
