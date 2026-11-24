"""API tests for the download-mirror endpoints (GET/PUT /ai/download-mirrors)
and for the download-source fields on /ai/cores."""
from app.services import settings_registry


def test_get_download_mirrors_reports_default_policy(client):
    resp = client.get("/api/v1/ai/download-mirrors")
    assert resp.status_code == 200
    body = resp.json()
    assert body["mode"] == "mirror_first"
    assert {m["id"] for m in body["modes"]} == {"auto", "mirror_first", "primary_only"}
    assert body["ghproxy_base"] == "https://ghproxy.cn"
    assert body["hf_mirror_base"] == "https://hf-mirror.com"


def test_put_download_mirrors_persists_and_get_reflects_it(client, db_session):
    from sqlalchemy import select

    from app.models.system import SystemSetting

    resp = client.put("/api/v1/ai/download-mirrors", json={"mode": "auto"})
    assert resp.status_code == 200
    assert resp.json()["mode"] == "auto"

    # Persisted in system_settings (checked on the test session itself:
    # settings_registry.runtime() opens its own session, which cannot see
    # this fixture's uncommitted in-memory transaction — in production,
    # separate connections see the committed row).
    row = db_session.scalar(
        select(SystemSetting).where(SystemSetting.key == "download.mirror_mode"))
    assert row is not None and row.value == "auto"

    # Restore the default for other tests (registry cache is invalidated on write).
    resp = client.put("/api/v1/ai/download-mirrors", json={"mode": "mirror_first"})
    assert resp.status_code == 200
    assert resp.json()["mode"] == "mirror_first"
    settings_registry.invalidate()


def test_put_download_mirrors_rejects_bad_mode(client):
    resp = client.put("/api/v1/ai/download-mirrors", json={"mode": "bogus"})
    assert resp.status_code == 422


def test_put_download_mirrors_custom_bases(client):
    resp = client.put("/api/v1/ai/download-mirrors", json={"ghproxy_base": "https://gh.example"})
    assert resp.status_code == 200
    assert resp.json()["ghproxy_base"] == "https://gh.example"
    resp = client.put("/api/v1/ai/download-mirrors", json={"ghproxy_base": "https://ghproxy.cn"})
    assert resp.status_code == 200
    settings_registry.invalidate()


def test_list_cores_exposes_candidate_sources(client):
    resp = client.get("/api/v1/ai/cores")
    assert resp.status_code == 200
    rows = {r["id"]: r for r in resp.json()}
    hf = rows["llm-qwen2.5-0.5b-instruct-q4"]
    assert hf["download_source"] is None  # never downloaded in this test DB
    hosts = [s["url"] for s in hf["download_sources"]]
    assert any("modelscope.cn" in u for u in hosts)
    assert any("hf-mirror.com" in u for u in hosts)
    js = rows["chartjs"]
    assert any("unpkg.com" in s["url"] for s in js["download_sources"])


def test_download_local_pack_reports_its_source(client):
    # ai-diagnosis-rules is a bundled local:// pack — no network involved,
    # but it still flows through download_core_to_db and records the source.
    resp = client.post("/api/v1/ai/cores/ai-diagnosis-rules/download")
    assert resp.status_code == 200
    body = resp.json()
    assert body["in_db"] is True
    assert body["download_source"] == "local://cores/ai/diagnosis_rules.json"
